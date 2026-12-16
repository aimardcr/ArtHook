param(
    [ValidateSet('debug', 'release')]
    [string]$Variant = 'release',
    [string[]]$Serials,
    [ValidateSet('arm64-v8a', 'armeabi-v7a', 'x86_64', 'x86')]
    [string]$Abi,
    [ValidatePattern('^[a-zA-Z0-9_]+$')]
    [string]$Only,
    [ValidateRange(0, 1800)]
    [int]$BootWaitSeconds = 240,
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$Variant = $Variant.ToLowerInvariant()

$sdk = $env:ANDROID_HOME
if (-not $sdk) {
    $sdk = Join-Path $env:LOCALAPPDATA 'Android\Sdk'
    $env:ANDROID_HOME = $sdk
}
$adb = Join-Path $sdk 'platform-tools\adb.exe'
if (-not (Test-Path -LiteralPath $adb)) {
    throw "adb.exe not found at $adb"
}

$appApk = Join-Path $PSScriptRoot "app\build\outputs\apk\$Variant\app-$Variant.apk"
$testApk = Join-Path $PSScriptRoot "app\build\outputs\apk\androidTest\$Variant\app-$Variant-androidTest.apk"

if (-not $SkipBuild) {
    $tasks = @(":app:assemble$($Variant.Substring(0, 1).ToUpper() + $Variant.Substring(1))")
    $tasks += ":app:assemble$($Variant.Substring(0, 1).ToUpper() + $Variant.Substring(1))AndroidTest"
    if ($Variant -eq 'release') { $tasks += '-ParthookTestRelease=true' }
    Push-Location $PSScriptRoot
    try {
        & (Join-Path $PSScriptRoot 'gradlew.bat') @tasks '--console=plain'
        if ($LASTEXITCODE -ne 0) { throw 'Gradle build failed' }
    } finally {
        Pop-Location
    }
}

if (-not (Test-Path -LiteralPath $appApk) -or
    -not (Test-Path -LiteralPath $testApk)) {
    throw 'Test APKs are missing; rerun without -SkipBuild'
}

# Check the APK before install -r can replace a working app on any device.
# The single-ABI build shares the universal APK's output path.
$requiredLibrary = if ($Only -ceq 'art_only') { 'libartbaseline.so' } else { 'libarthooktest.so' }
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($appApk)
try {
    $libraryAbis = @(foreach ($entry in $archive.Entries) {
        if ($entry.FullName -cmatch '^lib/([^/]+)/([^/]+)$' -and $Matches[2] -ceq $requiredLibrary) {
            $Matches[1]
        }
    })
} finally {
    $archive.Dispose()
}
if ($libraryAbis.Count -eq 0) {
    $hint = if ($Only -ceq 'art_only') { 'Rebuild both APKs.' } else {
        'Use -Only art_only for a fixture APK or rebuild the universal APKs.'
    }
    throw "Missing $requiredLibrary in $appApk. $hint"
}
if ($Abi -and $libraryAbis -cnotcontains $Abi.ToLowerInvariant()) {
    throw "$requiredLibrary is unavailable for $Abi in $appApk. The APK contains it for $($libraryAbis -join ', ')."
}

if (-not $Serials -or $Serials.Count -eq 0) {
    $deviceLines = & $adb devices
    if ($LASTEXITCODE -ne 0) { throw 'adb devices failed' }
    $Serials = @($deviceLines | ForEach-Object {
        if ($_ -match '^(\S+)\s+device(?:\s|$)') { $Matches[1] }
    })
}
if ($Serials.Count -eq 0) { throw 'No connected devices' }

function Invoke-Adb {
    param([string]$Serial, [string[]]$Arguments)
    # Windows PowerShell may otherwise stop the entire matrix on adb stderr.
    $ErrorActionPreference = 'Continue'
    $lines = & $adb -s $Serial @Arguments 2>&1
    [pscustomobject]@{
        ExitCode = $LASTEXITCODE
        Output = ($lines -join [Environment]::NewLine)
    }
}

function Wait-AndroidRuntime {
    param([string]$Serial)
    # A device can appear in adb before PackageManager starts. During a
    # framework restart the boot property may already be set.
    $timer = [System.Diagnostics.Stopwatch]::StartNew()
    do {
        $boot = Invoke-Adb $Serial @('shell', 'getprop', 'sys.boot_completed')
        $pending = 'Android boot'
        if ($boot.ExitCode -ne 0) {
            # ADB registers a newly started emulator as offline before the
            # guest accepts shell commands. Other errors need attention.
            if ($boot.Output -notmatch '(?m)^(?:adb(?:\.exe)?: )?(?:error: )?device offline\r?$') {
                return "ADB unavailable on $Serial. $($boot.Output)"
            }
            $pending = 'ADB connection (device offline)'
        } elseif ($boot.Output.Trim() -eq '1') {
            $pending = $null
            # Package and activity can both respond before the settings
            # provider is usable. SystemServer publishes window afterwards.
            foreach ($name in 'package', 'activity', 'window') {
                $check = Invoke-Adb $Serial @('shell', 'service', 'check', $name)
                # A missing service also returns zero. Require the positive
                # response on its own line since adb can add diagnostics.
                if ($check.ExitCode -ne 0 -or
                    ($check.Output -split '\r?\n') -notcontains "Service ${name}: found") {
                    $pending = "Android $name service"
                    break
                }
            }
            if (-not $pending) { return }
        }
        if ($timer.Elapsed.TotalSeconds -ge $BootWaitSeconds) {
            return "$pending unavailable after $BootWaitSeconds seconds"
        }
        Start-Sleep -Seconds 1
    } while ($true)
}

function Get-AndroidSystemServerPid {
    param([string]$Serial)
    $server = Invoke-Adb $Serial @('shell', 'pidof', 'system_server')
    if ($server.ExitCode -eq 0 -and $server.Output.Trim() -match '^[0-9]+$') {
        return $server.Output.Trim()
    }
}

function Write-ArtRuntimeInfo {
    param([string]$Serial, [string]$Api)
    $build = Invoke-Adb $Serial @('shell', 'getprop', 'ro.build.id')
    $buildId = if ($build.ExitCode -eq 0 -and $build.Output.Trim()) { $build.Output.Trim() } else { 'unknown' }
    $art = 'not reported'
    # An OS release alone does not identify the installed ART module.
    if ($Api -match '^\d+$' -and [int]$Api -ge 30) {
        $packages = Invoke-Adb $Serial @('shell', 'pm', 'list', 'packages',
            '--apex-only', '--show-versioncode', 'android.art')
        if ($packages.ExitCode -eq 0 -and
            $packages.Output -match '(?m)^package:(com\.(?:google\.)?android\.art)\s+versionCode:(\d+)\s*$') {
            $art = "$($Matches[1]) versionCode=$($Matches[2])"
        }
    }
    Write-Host "$Serial Android build=$buildId ART=$art"
}

$component = 'com.ak4ne.arthooktest.test/androidx.test.runner.AndroidJUnitRunner'
$installArgs = @('install', '-r')
if ($Abi) { $installArgs += @('--abi', $Abi.ToLowerInvariant()) }
$instrumentArgs = @('shell', 'am', 'instrument', '-w', '-e', 'class',
    'com.ak4ne.arthooktest.HookSuiteTest', '-e', 'matrix', 'true',
    '-e', 'expectedVariant', $Variant)
if ($Only) {
    $instrumentArgs += @('-e', 'only', $Only)
    Write-Host "Running only $Only"
}
$instrumentArgs += $component
$buildPattern = '(?m)^ARTHOOK_BUILD app=(debug|release) test=(debug|release)\r*$'
$summaryPattern = '(?m)^ARTHOOK_RESULT abi=(\S+) bits=(32|64) pageBytes=(\d+) pass=(\d+) fail=(\d+) skip=(\d+) total=(\d+)\r*$'
$results = @()
foreach ($serial in $Serials) {
    Write-Host "Testing $Variant on $serial"
    $readyError = Wait-AndroidRuntime $serial
    $model = $api = $null
    $loadedAbi = $bits = $pageBytes = $passed = $failed = $skipped = $null

    $serverBefore = $null
    $appInstall = $null
    if (-not $readyError) {
        $model = (Invoke-Adb $serial @('shell', 'getprop', 'ro.product.model')).Output.Trim()
        $api = (Invoke-Adb $serial @('shell', 'getprop', 'ro.build.version.sdk')).Output.Trim()
        if ($Only -ceq 'art_only') { Write-ArtRuntimeInfo $serial $api }
        $serverBefore = Get-AndroidSystemServerPid $serial
        $appInstall = Invoke-Adb $serial ($installArgs + $appApk)
    }
    $testInstall = if ($null -ne $appInstall -and $appInstall.ExitCode -eq 0 -and
                       $appInstall.Output -match 'Success') {
        Invoke-Adb $serial ($installArgs + $testApk)
    } else { $null }

    $result = 'FAIL'
    $detail = ''
    if ($readyError) {
        $detail = $readyError
    } elseif ($appInstall.ExitCode -ne 0 -or $appInstall.Output -notmatch 'Success') {
        $detail = "app install: $($appInstall.Output)"
    } elseif ($null -eq $testInstall -or $testInstall.ExitCode -ne 0 -or
              $testInstall.Output -notmatch 'Success') {
        $detail = "test install: $($testInstall.Output)"
    } else {
        $run = Invoke-Adb $serial $instrumentArgs
        $builds = [regex]::Matches($run.Output, $buildPattern)
        # Android can cancel instrumentation with a shortMsg even when
        # adb exits successfully. The runner's last line may lack a newline.
        if ($run.Output -match 'INSTRUMENTATION_RESULT: shortMsg=([^\r\n]+)') {
            $detail = "Android ended instrumentation. $($Matches[1])"
            $starts = [regex]::Matches($run.Output, '(?m)^ARTHOOK_START ([a-zA-Z0-9_]+)\r*$')
            if ($starts.Count -gt 0) {
                $lastCase = $starts[$starts.Count - 1].Groups[1].Value
                $detail += " The last case announced was $lastCase."
            }
        } elseif ($builds.Count -eq 1 -and
                  ($builds[0].Groups[1].Value -ne $Variant -or $builds[0].Groups[2].Value -ne $Variant)) {
            $detail = "Requested $Variant, installed app=$($builds[0].Groups[1].Value) test=$($builds[0].Groups[2].Value). Rebuild both APKs."
        } elseif ($builds.Count -ne 1 -and $run.Output -match $summaryPattern) {
            # An older test APK can ignore expectedVariant and still report success.
            $detail = 'Cannot verify the installed build. Rebuild both APKs without -SkipBuild.'
        } elseif ($run.Output -match $summaryPattern) {
            $loadedAbi = $Matches[1]
            $bits = [int]$Matches[2]
            $pageBytes = [int]$Matches[3]
            $passed = [int]$Matches[4]
            $failed = [int]$Matches[5]
            $skipped = [int]$Matches[6]
            $total = [int]$Matches[7]
            if ($Abi -and $loadedAbi -ne $Abi) {
                $detail = "requested ABI $Abi, loaded $loadedAbi"
            } elseif ($loadedAbi -eq 'unknown' -or $pageBytes -le 0) {
                $detail = 'Test runtime information unavailable'
            } elseif ($run.ExitCode -eq 0 -and $run.Output -match '(?m)^OK \(1 test\)\r*$' -and
                      $total -gt 0 -and $passed -eq $total -and $failed -eq 0 -and $skipped -eq 0) {
                $result = 'PASS'
            }
        }
        if ($result -ne 'PASS') {
            $failureLines = @($run.Output -split '[\r\n]+' |
                Where-Object { $_ -match 'arthook suite \(pass=' -or
                               $_ -match '^  (FAIL|SKIP|TIMEOUT) ' } |
                Select-Object -Unique)
            if ($failureLines.Count -gt 0) {
                $detail = (@($detail) + $failureLines | Where-Object { $_ }) -join [Environment]::NewLine
            } elseif (-not $detail) {
                $detail = "Missing or incomplete matrix result. $($run.Output.Trim())"
            }
        }
    }

    if ($serverBefore -and (Get-AndroidSystemServerPid $serial) -ne $serverBefore) {
        $result = 'FAIL'
        $detail = "Android system_server changed or became unavailable during the run. $detail".Trim()
    }
    $results += [pscustomobject]@{
        Serial = $serial
        Model = $model
        API = $api
        ABI = $loadedAbi
        Bits = $bits
        PageBytes = $pageBytes
        Pass = $passed
        Fail = $failed
        Skip = $skipped
        Result = $result
    }
    if ($detail) { Write-Warning "$serial $detail" }
}

$results | Format-Table -AutoSize
if (@($results | Where-Object Result -ne 'PASS').Count -ne 0) { exit 1 }
