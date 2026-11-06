[CmdletBinding()]
param(
    [ValidateSet('All', 'GUI', 'Reconstruction', 'Scanners')]
    [string]$Component = 'All',
    [string]$Configuration = 'Release',
    [switch]$RunTests,
    [switch]$CheckOnly
)
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$modules = switch ($Component) {
    'GUI' { 'reconstruction_gui' }
    'Reconstruction' { 'reconstruction_cpp' }
    'Scanners' { 'PST16_CyclicGC/cpp'; 'rotary_scan' }
    'All' { 'reconstruction_cpp'; 'reconstruction_gui'; 'PST16_CyclicGC/cpp'; 'rotary_scan' }
}
$previousPluginPath = $env:QT_QPA_PLATFORM_PLUGIN_PATH
try {
    foreach ($module in $modules) {
        $buildDirectory = Join-Path $repoRoot "applications/$module/build"
        $cache = Join-Path $buildDirectory 'CMakeCache.txt'
        if (-not (Test-Path -LiteralPath $cache -PathType Leaf)) {
            throw "Configure applications/$module with its existing dependency settings first; cache missing: $cache"
        }
        Write-Output "${module}: $buildDirectory"
        if ($CheckOnly) { continue }
        & cmake --build $buildDirectory --config $Configuration --parallel 1
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        if ($RunTests) {
            if (-not (Test-Path -LiteralPath (Join-Path $buildDirectory 'CTestTestfile.cmake') -PathType Leaf)) {
                Write-Output "${module}: no CTest suite is registered; build only."
                continue
            }
            # Use plugins from the Qt version selected by this CMake cache.
            $qt = Select-String -LiteralPath $cache -Pattern '^Qt6_DIR:[^=]+=(.+)$'
            if ($qt) {
                $plugins = [IO.Path]::GetFullPath((Join-Path $qt.Matches[0].Groups[1].Value '../../../plugins/platforms'))
                if (Test-Path -LiteralPath $plugins -PathType Container) {
                    $env:QT_QPA_PLATFORM_PLUGIN_PATH = $plugins
                }
            }
            & ctest --test-dir $buildDirectory -C $Configuration --output-on-failure --no-tests=error
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
    }
} finally {
    $env:QT_QPA_PLATFORM_PLUGIN_PATH = $previousPluginPath
}
