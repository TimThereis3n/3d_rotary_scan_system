param(
    [string]$JavaHome = $env:JAVA_HOME,
    [switch]$Bootstrap,
    [string[]]$Tasks = @('assembleDebug', 'testDebugUnitTest', 'lintDebug')
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$projectRoot = Split-Path $PSScriptRoot -Parent
$toolRoot = Join-Path $projectRoot 'build/toolchain'
if (-not $JavaHome) {
    $javaCommand = Get-Command javac -ErrorAction SilentlyContinue
    if ($javaCommand) { $JavaHome = Split-Path (Split-Path $javaCommand.Source -Parent) -Parent }
}
if (-not (Test-Path -LiteralPath (Join-Path $JavaHome 'bin/java.exe'))) {
    throw 'Set JAVA_HOME or pass -JavaHome with a JDK 17 or newer.'
}
$env:JAVA_HOME = $JavaHome
$env:GRADLE_USER_HOME = Join-Path $projectRoot 'build/gradle-cache'
$env:ANDROID_USER_HOME = Join-Path $projectRoot 'build/android-user'
$sdkRoot = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $toolRoot 'sdk' }
$env:ANDROID_HOME = $sdkRoot
$gradleRoot = Join-Path $toolRoot 'gradle-8.13'

function Get-CheckedArchive([string]$Url, [string]$OutputPath, [string]$ExpectedHash) {
    if (-not (Test-Path -LiteralPath $OutputPath)) {
        Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile "$OutputPath.part" -TimeoutSec 600
        Move-Item -LiteralPath "$OutputPath.part" -Destination $OutputPath
    }
    if ((Get-FileHash -LiteralPath $OutputPath -Algorithm SHA256).Hash -ne $ExpectedHash) {
        throw "SHA256 mismatch for $OutputPath; retained for inspection."
    }
}

if ($Bootstrap) {
    New-Item -ItemType Directory -Force -Path $toolRoot | Out-Null
    if (-not (Test-Path -LiteralPath (Join-Path $gradleRoot 'bin/gradle.bat'))) {
        $hashResponse = Invoke-WebRequest -UseBasicParsing -Uri 'https://services.gradle.org/distributions/gradle-8.13-bin.zip.sha256'
        $gradleHash = if ($hashResponse.Content -is [byte[]]) { [Text.Encoding]::UTF8.GetString($hashResponse.Content).Trim() } else { $hashResponse.Content.Trim() }
        if ($gradleHash -notmatch '^[a-fA-F0-9]{64}$') { throw 'Invalid official Gradle checksum response.' }
        $archive = Join-Path $toolRoot 'gradle-8.13-bin.zip'
        Get-CheckedArchive 'https://services.gradle.org/distributions/gradle-8.13-bin.zip' $archive $gradleHash
        Expand-Archive -LiteralPath $archive -DestinationPath $toolRoot
    }
    $sdkManager = Join-Path $sdkRoot 'cmdline-tools/latest/bin/sdkmanager.bat'
    if (-not (Test-Path -LiteralPath $sdkManager)) {
        $archive = Join-Path $toolRoot 'commandlinetools-win-15859902_latest.zip'
        Get-CheckedArchive 'https://dl.google.com/android/repository/commandlinetools-win-15859902_latest.zip' $archive '90ae805d20434428bffcb699c290860f19bb5f66a67e6b330067e3de801fb04a'
        $unpackPath = Join-Path $toolRoot 'commandline-unpack'
        Expand-Archive -LiteralPath $archive -DestinationPath $unpackPath
        New-Item -ItemType Directory -Force -Path (Join-Path $sdkRoot 'cmdline-tools') | Out-Null
        Move-Item -LiteralPath (Join-Path $unpackPath 'cmdline-tools') -Destination (Join-Path $sdkRoot 'cmdline-tools/latest')
    }
    1..30 | ForEach-Object { 'y' } | & $sdkManager "--sdk_root=$sdkRoot" '--licenses' *> (Join-Path $toolRoot 'sdk-licenses.log')
    if ($LASTEXITCODE -ne 0) { throw 'SDK licenses could not be processed.' }
    & $sdkManager "--sdk_root=$sdkRoot" 'platform-tools' 'platforms;android-36' 'build-tools;36.0.0'
    if ($LASTEXITCODE -ne 0) { throw 'SDK installation failed.' }
}
if (-not (Test-Path -LiteralPath (Join-Path $gradleRoot 'bin/gradle.bat'))) {
    throw 'Gradle toolchain missing. Run with -Bootstrap once, or use Android Studio.'
}
Push-Location $projectRoot
try {
    $networkArgs = @()
    $proxyValue = if ($env:HTTPS_PROXY) { $env:HTTPS_PROXY } else { $env:HTTP_PROXY }
    if (-not $proxyValue) {
        $probe = [Uri]'https://dl.google.com'
        $systemProxy = [System.Net.WebRequest]::GetSystemWebProxy().GetProxy($probe)
        if ($systemProxy -and $systemProxy.Host -ne $probe.Host) { $proxyValue = $systemProxy.AbsoluteUri }
    }
    if ($proxyValue) {
        $proxyAddress = [Uri]$proxyValue
        if ($proxyAddress.UserInfo) { throw 'Configure authenticated proxies in your private Gradle settings.' }
        $networkArgs = @("-Dhttps.proxyHost=$($proxyAddress.Host)", "-Dhttps.proxyPort=$($proxyAddress.Port)",
                         "-Dhttp.proxyHost=$($proxyAddress.Host)", "-Dhttp.proxyPort=$($proxyAddress.Port)")
    }
    & (Join-Path $gradleRoot 'bin/gradle.bat') '--no-daemon' '--console=plain' @networkArgs @Tasks
    if ($LASTEXITCODE -ne 0) { throw "Gradle failed with code $LASTEXITCODE" }
} finally { Pop-Location }
