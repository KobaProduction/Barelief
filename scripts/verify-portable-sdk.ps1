param(
    [string]$CxxCompiler = '',
    [string]$CCompiler = '',
    [string]$BdspSourceDirectory = ''
)
$ErrorActionPreference = 'Stop'
$taskBuildJobs = & python (Join-Path $PSScriptRoot 'quality_cpu.py')
if ($LASTEXITCODE -ne 0) { throw 'Could not determine build parallelism' }
$taskRoot = Split-Path -Parent $PSScriptRoot
$taskBuild = Join-Path $taskRoot 'cmake-build-sdk'
$taskPrefix = Join-Path $taskBuild 'install'
$taskConsumer = Join-Path $taskBuild 'consumer'
function Invoke-Checked {
    param([string]$Program, [string[]]$Arguments)
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed with exit code $LASTEXITCODE" }
}
function Get-SdkCacheValue {
    param([string]$Name)
    $taskPattern = '^' + [regex]::Escape($Name) + ':[^=]*=(.*)$'
    foreach ($taskLine in Get-Content -LiteralPath (Join-Path $taskBuild 'CMakeCache.txt')) {
        if ($taskLine -match $taskPattern) { return $Matches[1] }
    }
    throw "Missing SDK cache entry: $Name"
}
$taskConfigure = @('--preset', 'sdk')
if ($CxxCompiler) { $taskConfigure += "-DCMAKE_CXX_COMPILER=$CxxCompiler" }
if ($CCompiler) { $taskConfigure += "-DCMAKE_C_COMPILER=$CCompiler" }
if ($BdspSourceDirectory) { $taskConfigure += "-DFETCHCONTENT_SOURCE_DIR_BDSP=$BdspSourceDirectory" }
Push-Location -LiteralPath $taskRoot
$taskOriginalPath = $env:PATH
try {
    Invoke-Checked cmake $taskConfigure
    $taskSelectedCxxCompiler = Get-SdkCacheValue 'CMAKE_CXX_COMPILER'
    $taskSelectedCCompiler = Get-SdkCacheValue 'CMAKE_C_COMPILER'
    $taskCompilerOptions = @(
        "-DCMAKE_CXX_COMPILER=$taskSelectedCxxCompiler",
        "-DCMAKE_C_COMPILER=$taskSelectedCCompiler",
        "-DCMAKE_MAKE_PROGRAM=$(Get-SdkCacheValue 'CMAKE_MAKE_PROGRAM')"
    )
    $env:PATH = (Split-Path -Parent $taskSelectedCxxCompiler) + ';' + $env:PATH
    Invoke-Checked cmake @('--build', '--preset', 'sdk', '--parallel', $taskBuildJobs)
    Invoke-Checked ctest @('--preset', 'sdk', '--no-tests=error')
    Invoke-Checked cmake @('--install', $taskBuild, '--prefix', $taskPrefix)
    Invoke-Checked cmake (@('-S', (Join-Path $taskRoot 'tests/platform/sdk_consumer'), '-B', $taskConsumer,
        '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_PREFIX_PATH=$taskPrefix") + $taskCompilerOptions)
    Invoke-Checked cmake @('--build', $taskConsumer, '--parallel', $taskBuildJobs)
    Invoke-Checked ctest @('--test-dir', $taskConsumer, '--output-on-failure', '--no-tests=error')

    $taskCoreBuild = Join-Path $taskBuild 'constrained-core'
    $taskCorePrefix = Join-Path $taskCoreBuild 'install'
    Invoke-Checked cmake (@('-S', $taskRoot, '-B', $taskCoreBuild, '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_BARELIEF_CORE=ON', '-DBUILD_GUI=OFF', '-DBUILD_TESTING=OFF',
        '-DPORTABLE_DISABLE_EXCEPTIONS_RTTI=ON', '-DPORTABLE_DSP_MAX_FFT_SIZE=4096',
        "-DCMAKE_PREFIX_PATH=$taskPrefix") + $taskCompilerOptions)
    Invoke-Checked cmake @('--build', $taskCoreBuild, '--parallel', $taskBuildJobs)
    Invoke-Checked cmake @('--install', $taskCoreBuild, '--prefix', $taskCorePrefix)
    $taskHostBuild = Join-Path $taskBuild 'installed-host'
    Invoke-Checked cmake (@('-S', (Join-Path $taskRoot 'tests/platform/embedded_sdk_host'), '-B', $taskHostBuild,
        '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_PREFIX_PATH=$taskCorePrefix;$taskPrefix") + $taskCompilerOptions)
    Invoke-Checked cmake @('--build', $taskHostBuild, '--parallel', $taskBuildJobs)
    Invoke-Checked ctest @('--test-dir', $taskHostBuild, '--output-on-failure', '--no-tests=error')

    # The component smoke independently compiles installed firmware sources against API stubs.
    $taskComponentBuild = Join-Path $taskBuild 'installed-component'
    $taskBdspSources = if ($BdspSourceDirectory) { $BdspSourceDirectory } else { Join-Path $taskBuild '_deps/bdsp-src' }
    Invoke-Checked cmake (@('-S', (Join-Path $taskRoot 'tests/platform/embedded_sdk_component'), '-B', $taskComponentBuild,
        '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
        "-DSDK_ROOT=$(Join-Path $taskPrefix 'share/PortableDSP/embedded')",
        "-DCORE_ROOT=$(Join-Path $taskCorePrefix 'share/BareliefCore/embedded')",
        "-DBDSP_SOURCE_DIR=$taskBdspSources") + $taskCompilerOptions)
    Invoke-Checked cmake @('--build', $taskComponentBuild, '--parallel', $taskBuildJobs)
    Invoke-Checked ctest @('--test-dir', $taskComponentBuild, '--output-on-failure', '--no-tests=error')
    Write-Output 'Installed SDK/Core host links and source-component smoke verified. Native ESP-IDF, optimized backend and hardware remain separate checks.'
} finally {
    $env:PATH = $taskOriginalPath
    Pop-Location
}
