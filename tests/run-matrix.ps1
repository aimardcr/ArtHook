param(
    [ValidateSet('debug', 'release')]
    [string]$Variant = 'release',
    [string[]]$Serials,
    [ValidateSet('arm64-v8a', 'armeabi-v7a', 'x86_64', 'x86')]
    [string]$Abi,
    [ValidatePattern('^[a-zA-Z0-9_]+$')]
    [string]$Only,
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'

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

$component = 'com.ak4ne.arthooktest.test/androidx.test.runner.AndroidJUnitRunner'
$installArgs = @('install', '-r')
if ($Abi) { $installArgs += @('--abi', $Abi.ToLowerInvariant()) }
$instrumentArgs = @('shell', 'am', 'instrument', '-w', '-e', 'class',
    'com.ak4ne.arthooktest.HookSuiteTest', '-e', 'matrix', 'true')
if ($Only) {
    $instrumentArgs += @('-e', 'only', $Only)
    Write-Host "Running only $Only"
}
$instrumentArgs += $component
$summaryPattern = '(?m)^ARTHOOK_RESULT abi=(\S+) bits=(32|64) pageBytes=(\d+) pass=(\d+) fail=(\d+) skip=(\d+) total=(\d+)\r*$'
$results = @()
foreach ($serial in $Serials) {
    Write-Host "Testing $Variant on $serial"
    $model = (Invoke-Adb $serial @('shell', 'getprop', 'ro.product.model')).Output.Trim()
    $api = (Invoke-Adb $serial @('shell', 'getprop', 'ro.build.version.sdk')).Output.Trim()
    $loadedAbi = $bits = $pageBytes = $passed = $failed = $skipped = $null

    $appInstall = Invoke-Adb $serial ($installArgs + $appApk)
    $testInstall = if ($appInstall.ExitCode -eq 0 -and
                       $appInstall.Output -match 'Success') {
        Invoke-Adb $serial ($installArgs + $testApk)
    } else { $null }

    $result = 'FAIL'
    $detail = ''
    if ($appInstall.ExitCode -ne 0 -or $appInstall.Output -notmatch 'Success') {
        $detail = "app install: $($appInstall.Output)"
    } elseif ($null -eq $testInstall -or $testInstall.ExitCode -ne 0 -or
              $testInstall.Output -notmatch 'Success') {
        $detail = "test install: $($testInstall.Output)"
    } else {
        $run = Invoke-Adb $serial $instrumentArgs
        if ($run.Output -match $summaryPattern) {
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
