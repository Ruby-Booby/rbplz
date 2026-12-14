param([ValidateRange(100, 1000000)] [int] $FuzzIterations = 10000)

$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$toolRoot = Join-Path $projectRoot '.tools'
$zigRoot = Get-ChildItem -LiteralPath $toolRoot -Directory -Filter 'zig-x86_64-windows-*' |
    Sort-Object Name -Descending |
    Select-Object -First 1
if ($null -eq $zigRoot) { throw 'The native compiler toolchain is missing.' }
$zig = Join-Path $zigRoot.FullName 'zig.exe'
$nativeRoot = Join-Path $projectRoot 'src\native'
$testRoot = Join-Path $toolRoot 'native-build\bytecode-security'
$compiler = Join-Path $projectRoot 'artifacts\rbplzc.exe'
New-Item -ItemType Directory -Force -Path $testRoot | Out-Null

function Invoke-Checked {
    param([string] $Executable, [string[]] $Arguments, [hashtable] $Environment = @{})
    $start = [System.Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $Executable
    $start.WorkingDirectory = $projectRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($argument in $Arguments) { [void]$start.ArgumentList.Add($argument) }
    foreach ($entry in $Environment.GetEnumerator()) { $start.Environment[$entry.Key] = $entry.Value }
    $process = [System.Diagnostics.Process]::new()
    $process.StartInfo = $start
    [void]$process.Start()
    $outputTask = $process.StandardOutput.ReadToEndAsync()
    $errorTask = $process.StandardError.ReadToEndAsync()
    if (!$process.WaitForExit(180000)) { $process.Kill($true); throw "Timed out: $Executable" }
    $process.WaitForExit()
    $output = $outputTask.GetAwaiter().GetResult()
    $errorOutput = $errorTask.GetAwaiter().GetResult()
    if ($process.ExitCode -ne 0) { throw "Bytecode test failed with exit $($process.ExitCode): $errorOutput" }
    if ($errorOutput -match 'AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer|SUMMARY:') { throw "Sanitizer finding: $errorOutput" }
    $process.Dispose()
}

$source = Join-Path $projectRoot 'tests\native_bytecode_tests.c'
$normal = Join-Path $testRoot 'bytecode-tests.exe'
$sanitized = Join-Path $testRoot 'bytecode-tests-sanitize.exe'
& $zig cc -std=c17 -O2 -Wall -Wextra -Werror -I $nativeRoot -target x86_64-windows-gnu (Join-Path $nativeRoot 'rbplz_core.c') $source -o $normal
if ($LASTEXITCODE -ne 0) { throw 'Native bytecode test build failed.' }
& $zig cc -std=c17 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer '-fsanitize=address,undefined' -I $nativeRoot -target x86_64-windows-gnu (Join-Path $nativeRoot 'rbplz_core.c') $source -o $sanitized
if ($LASTEXITCODE -ne 0) { throw 'Sanitized bytecode test build failed.' }

$environment = @{ ASAN_OPTIONS = 'detect_leaks=1:halt_on_error=1'; UBSAN_OPTIONS = 'halt_on_error=1:print_stacktrace=1' }
Invoke-Checked -Executable $normal -Arguments @('targeted')
Invoke-Checked -Executable $sanitized -Arguments @('targeted') -Environment $environment
Invoke-Checked -Executable $sanitized -Arguments @('fuzz', $FuzzIterations.ToString()) -Environment $environment

$languageImage = Join-Path $testRoot 'language.rbx'
& $compiler image (Join-Path $projectRoot 'tests\language.rbplz') -o $languageImage
if ($LASTEXITCODE -ne 0) { throw 'The compiler failed to encode the language-test image through the validator.' }
Invoke-Checked -Executable $sanitized -Arguments @('decode', $languageImage) -Environment $environment

Write-Host "Strict bytecode validation and $FuzzIterations deterministic RBX2/RBU3 mutation rounds passed under ASan and UBSan."
