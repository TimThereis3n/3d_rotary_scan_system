param(
    [string]$Serial = 'emulator-5554',
    [string]$Store,
    [string]$JavaHome = $env:JAVA_HOME,
    [switch]$NoBuild
)
$ErrorActionPreference='Stop'
$moduleRoot=Split-Path $PSScriptRoot -Parent
if (-not $Store) { $Store=Join-Path $moduleRoot 'build/validation-store' }
if ($Serial -notmatch '^emulator-\d+$') { throw 'This destructive test fixture is restricted to an emulator serial.' }
$sdkRoot=if($env:ANDROID_HOME){$env:ANDROID_HOME}else{Join-Path $moduleRoot 'build/toolchain/sdk'}
$adbPath=Join-Path $sdkRoot 'platform-tools/adb.exe'
$isEmulator=& $adbPath -s $Serial shell getprop ro.kernel.qemu
if ($LASTEXITCODE -ne 0 -or $isEmulator.Trim() -ne '1') { throw 'The selected device is not a running emulator.' }
if (-not $NoBuild) { & "$PSScriptRoot/build.ps1" -JavaHome $JavaHome -Tasks @('assembleDebug','assembleDebugAndroidTest') }
$pairingPath=Join-Path $Store 'device.scanpair'
if (-not (Test-Path -LiteralPath $pairingPath)) { throw 'Prepare a local validation store and running HTTPS service first.' }
& $adbPath -s $Serial install -r "$moduleRoot/app/build/outputs/apk/debug/app-debug.apk"
if ($LASTEXITCODE -ne 0) { throw 'App APK install failed.' }
& $adbPath -s $Serial install -r "$moduleRoot/app/build/outputs/apk/androidTest/debug/app-debug-androidTest.apk"
if ($LASTEXITCODE -ne 0) { throw 'Test APK install failed.' }
$encoded=[Convert]::ToBase64String([IO.File]::ReadAllBytes($pairingPath))
$resultPath=Join-Path $moduleRoot 'build/instrumented-results.log'
& $adbPath -s $Serial shell am instrument -w -e pairingBase64 $encoded com.rotaryscan.companion.test/androidx.test.runner.AndroidJUnitRunner *> $resultPath
if ($LASTEXITCODE -ne 0) { throw 'Instrumentation command failed; inspect local result log.' }
$results=Get-Content -LiteralPath $resultPath -Raw
if ($results -notmatch 'OK \(5 tests\)' -or $results -match 'FAILURES|INSTRUMENTATION_FAILED') { throw 'Instrumented tests failed; inspect build/instrumented-results.log.' }
& $adbPath -s $Serial pull /sdcard/Android/data/com.rotaryscan.companion/files/verification "$moduleRoot/build/"
if ($LASTEXITCODE -ne 0) { throw 'Could not retrieve verification screenshots.' }
Write-Output 'Android16 instrumentation passed: 5 tests. Pairing credentials were not logged.'
