param(
    [ValidateSet('quick','dsp','node','pipeline','ui','capture','network','integration','performance','full')]
    [string]$Profile = 'quick',
    [string]$BuildDirectory = 'cmake-build-release',
    [string]$CTest = 'ctest',
    [string[]]$TestName = @(),
    [switch]$List
)
$ErrorActionPreference = 'Stop'
$testArgs = @('--test-dir', $BuildDirectory, '--output-on-failure', '--no-tests=error')
if ($TestName.Count) {
    # Exact named scenarios take precedence over broad profiles.
    $names = ($TestName | ForEach-Object { [regex]::Escape($_) }) -join '|'
    $testArgs += @('-R', "^($names)$")
} elseif ($Profile -ne 'full') {
    $label = switch ($Profile) {
        'network' { 'transport' }
        'pipeline' { 'runtime' }
        default { $Profile.ToLowerInvariant() }
    }
    $testArgs += @('-L', "^$label`$")
    if ($Profile -eq 'quick') {
        $testArgs += @('-LE', '^(integration|audit|native|long)$')
    } elseif ($Profile -eq 'node') {
        $testArgs += @('-LE', '^(integration|ui|audit|native|long)$')
    } elseif ($Profile -eq 'dsp') {
        $testArgs += @('-LE', '^(ui|native|graphics|performance|device|integration)$')
    } elseif ($Profile -in @('ui','integration')) {
        $testArgs += @('-LE', '^(audit|native)$')
    }
}
if ($List) { $testArgs += '-N' }
& $CTest @testArgs
exit $LASTEXITCODE
