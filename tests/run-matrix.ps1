param(
    [ValidateSet('debug', 'release')]
    [string]$Variant = 'release',
    [string[]]$Serials,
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
    $lines = & $adb -s $Serial @Arguments 2>&1
    [pscustomobject]@{
        ExitCode = $LASTEXITCODE
        Output = ($lines -join [Environment]::NewLine)
    }
}

$component = 'com.ak4ne.arthooktest.test/androidx.test.runner.AndroidJUnitRunner'
$results = @()
foreach ($serial in $Serials) {
    $model = (Invoke-Adb $serial @('shell', 'getprop', 'ro.product.model')).Output.Trim()
    $api = (Invoke-Adb $serial @('shell', 'getprop', 'ro.build.version.sdk')).Output.Trim()
    $abi = (Invoke-Adb $serial @('shell', 'getprop', 'ro.product.cpu.abi')).Output.Trim()

    $appInstall = Invoke-Adb $serial @('install', '-r', $appApk)
    $testInstall = if ($appInstall.ExitCode -eq 0 -and
                       $appInstall.Output -match 'Success') {
        Invoke-Adb $serial @('install', '-r', $testApk)
    } else { $null }

    $result = 'FAIL'
    $detail = ''
    if ($appInstall.ExitCode -ne 0 -or $appInstall.Output -notmatch 'Success') {
        $detail = "app install: $($appInstall.Output)"
    } elseif ($null -eq $testInstall -or $testInstall.ExitCode -ne 0 -or
              $testInstall.Output -notmatch 'Success') {
        $detail = "test install: $($testInstall.Output)"
    } else {
        $run = Invoke-Adb $serial @('shell', 'am', 'instrument', '-w', '-e',
            'class', 'com.ak4ne.arthooktest.HookSuiteTest', $component)
        if ($run.ExitCode -eq 0 -and $run.Output -match 'OK \(1 test\)') {
            $result = 'PASS'
        } else {
            $failureLines = @($run.Output -split '[\r\n]+' |
                Where-Object { $_ -match 'arthook suite \(pass=' -or
                               $_ -match '^  (FAIL|SKIP) ' } |
                Select-Object -Unique)
            $detail = if ($failureLines.Count -gt 0) {
                $failureLines -join '; '
            } else {
                $run.Output.Trim()
            }
        }
    }

    $results += [pscustomobject]@{
        Serial = $serial
        Model = $model
        API = $api
        ABI = $abi
        Result = $result
    }
    if ($detail) { Write-Warning "$serial $detail" }
}

$results | Format-Table -AutoSize
if (@($results | Where-Object Result -ne 'PASS').Count -ne 0) { exit 1 }
