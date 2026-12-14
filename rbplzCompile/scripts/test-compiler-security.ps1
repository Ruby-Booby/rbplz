param([ValidateRange(100, 100000)] [int] $FuzzIterations = 2000)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$toolRoot = Join-Path $projectRoot '.tools'
$zigRoot = Get-ChildItem -LiteralPath $toolRoot -Directory -Filter 'zig-x86_64-windows-*' | Sort-Object Name -Descending | Select-Object -First 1
if ($null -eq $zigRoot) { throw 'The native compiler toolchain is missing.' }
$zig = Join-Path $zigRoot.FullName 'zig.exe'
$compiler = Join-Path $projectRoot 'artifacts\rbplzc.exe'
$nativeRoot = Join-Path $projectRoot 'src\native'
$testRoot = Join-Path $toolRoot 'native-build\compiler-security'
$sourceRoot = Join-Path $testRoot 'project'
$subdirectory = Join-Path $sourceRoot 'sub'
$nl = [Environment]::NewLine
New-Item -ItemType Directory -Force -Path $testRoot, $sourceRoot, $subdirectory | Out-Null

function Write-Text {
    param([string] $Path, [string] $Text)
    [System.IO.File]::WriteAllText($Path, $Text, [System.Text.UTF8Encoding]::new($false))
}

function Invoke-Captured {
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
    $result = [pscustomobject]@{ ExitCode = $process.ExitCode; Output = $outputTask.GetAwaiter().GetResult(); Error = $errorTask.GetAwaiter().GetResult() }
    $process.Dispose()
    return $result
}

function Assert-Failed {
    param($Result, [string] $Contains)
    if ($Result.ExitCode -eq 0) { throw 'The compiler accepted a hostile source case.' }
    if (!$Result.Error.Contains($Contains, [StringComparison]::Ordinal)) { throw "Expected error text '$Contains', received '$($Result.Error)'." }
}

$outside = Join-Path $testRoot 'outside.rbplz'
$main = Join-Path $sourceRoot 'main.rbplz'
Write-Text $outside ("outsideValue = 7" + $nl)
Write-Text $main ('use "../outside.rbplz"' + $nl + 'pr(outsideValue)' + $nl)
$result = Invoke-Captured $compiler @('check', $main)
Assert-Failed $result 'outside the allowed import root'
if ($result.Error.Contains('outsideValue', [StringComparison]::Ordinal)) { throw 'A rejected import exposed source content.' }
$result = Invoke-Captured $compiler @('check', $main, '--import-root', $testRoot)
if ($result.ExitCode -ne 0) { throw "An explicitly allowed parent import failed: $($result.Error)" }

$absolute = $outside.Replace('\', '/')
Write-Text $main ('use "' + $absolute + '"' + $nl)
Assert-Failed (Invoke-Captured $compiler @('check', $main)) 'outside the allowed import root'
Write-Text $main ('use "helper.txt"' + $nl)
Assert-Failed (Invoke-Captured $compiler @('check', $main)) 'require a nonempty .rbplz path'

$cycleA = Join-Path $sourceRoot 'cycle-a.rbplz'
$cycleB = Join-Path $sourceRoot 'cycle-b.rbplz'
Write-Text $cycleA ('use "cycle-b.rbplz"' + $nl)
Write-Text $cycleB ('use "cycle-a.rbplz"' + $nl)
Assert-Failed (Invoke-Captured $compiler @('check', $cycleA)) 'Import cycle detected'
Write-Text $main ('use "missing.rbplz"' + $nl)
Assert-Failed (Invoke-Captured $compiler @('check', $main)) 'Cannot resolve the source path'

$invalidUtf8 = Join-Path $sourceRoot 'invalid-utf8.rbplz'
[System.IO.File]::WriteAllBytes($invalidUtf8, [byte[]](0xc0, 0xaf))
Assert-Failed (Invoke-Captured $compiler @('check', $invalidUtf8)) 'not valid UTF-8'
$embeddedNull = Join-Path $sourceRoot 'embedded-null.rbplz'
[System.IO.File]::WriteAllBytes($embeddedNull, [byte[]](0x78, 0x20, 0x3d, 0x20, 0x31, 0x00, 0x0a))
Assert-Failed (Invoke-Captured $compiler @('check', $embeddedNull)) 'contains a null byte'
$nonFinite = Join-Path $sourceRoot 'non-finite.rbplz'
Write-Text $nonFinite ('value = 1e999999' + $nl)
Assert-Failed (Invoke-Captured $compiler @('check', $nonFinite)) 'outside the finite supported range'

$large = Join-Path $sourceRoot 'large.rbplz'
Write-Text $large (';;' + ('x' * 100) + $nl)
Assert-Failed (Invoke-Captured $compiler @('check', $large, '--max-source-bytes', '64')) 'configured size limit'
$totalMain = Join-Path $sourceRoot 'total.rbplz'
Write-Text $totalMain ('use "total-a.rbplz"' + $nl + 'use "total-b.rbplz"' + $nl)
Write-Text (Join-Path $sourceRoot 'total-a.rbplz') (';;' + ('a' * 40))
Write-Text (Join-Path $sourceRoot 'total-b.rbplz') (';;' + ('b' * 40))
Assert-Failed (Invoke-Captured $compiler @('check', $totalMain, '--max-source-bytes', '64', '--max-total-source-bytes', '100')) 'total source-size limit'

$nestedExpression = Join-Path $sourceRoot 'nested-expression.rbplz'
Write-Text $nestedExpression ('value = ' + ('(' * 80) + '1' + (')' * 80) + $nl)
Assert-Failed (Invoke-Captured $compiler @('check', $nestedExpression, '--max-parse-depth', '32')) 'expression nesting limit'
$flatExpression = Join-Path $sourceRoot 'flat-expression.rbplz'
Write-Text $flatExpression ('value = 1' + (' + 1' * 80) + $nl)
Assert-Failed (Invoke-Captured $compiler @('check', $flatExpression, '--max-parse-depth', '32')) 'tree-depth limit'
$postfixExpression = Join-Path $sourceRoot 'postfix-expression.rbplz'
Write-Text $postfixExpression ('value = source' + ('()' * 80) + $nl)
Assert-Failed (Invoke-Captured $compiler @('check', $postfixExpression, '--max-parse-depth', '32')) 'tree-depth limit'
$nestedBlocks = Join-Path $sourceRoot 'nested-blocks.rbplz'
$blockText = [System.Text.StringBuilder]::new()
for ($index = 0; $index -lt 40; $index++) { [void]$blockText.AppendLine('*(true) <') }
[void]$blockText.AppendLine('pr(1)')
for ($index = 0; $index -lt 40; $index++) { [void]$blockText.AppendLine('>') }
Write-Text $nestedBlocks $blockText.ToString()
Assert-Failed (Invoke-Captured $compiler @('check', $nestedBlocks, '--max-parse-depth', '16')) 'block nesting limit'

for ($index = 0; $index -lt 6; $index++) {
    $text = if ($index -lt 5) { 'use "depth-' + ($index + 1) + '.rbplz"' + $nl } else { 'value = 1' + $nl }
    Write-Text (Join-Path $sourceRoot "depth-$index.rbplz") $text
}
Assert-Failed (Invoke-Captured $compiler @('check', (Join-Path $sourceRoot 'depth-0.rbplz'), '--max-import-depth', '3')) 'import nesting limit'

$secret = 'DO_NOT_ECHO_THIS_SECRET_52719'
$secretSource = Join-Path $sourceRoot 'secret-diagnostic.rbplz'
Write-Text $secretSource ('value = 1 "' + $secret + '"' + $nl)
$result = Invoke-Captured $compiler @('check', $secretSource)
if ($result.ExitCode -eq 0) { throw 'The compiler accepted a malformed secret-bearing source.' }
if ($result.Error.Contains($secret, [StringComparison]::Ordinal)) { throw 'Compiler diagnostics exposed string-literal contents.' }

$deterministic = Join-Path $sourceRoot 'deterministic.rbplz'
$firstImage = Join-Path $testRoot 'deterministic-1.rbx'
$secondImage = Join-Path $testRoot 'deterministic-2.rbx'
Write-Text $deterministic ('double(value) <' + $nl + ' ret value * 2' + $nl + '>' + $nl + 'pr(double(21))' + $nl)
$first = Invoke-Captured $compiler @('image', $deterministic, '-o', $firstImage)
$equivalentPath = Join-Path $subdirectory '..\deterministic.rbplz'
$second = Invoke-Captured $compiler @('image', $equivalentPath, '-o', $secondImage)
if ($first.ExitCode -ne 0 -or $second.ExitCode -ne 0) { throw 'Deterministic image compilation failed.' }
if ((Get-FileHash $firstImage -Algorithm SHA256).Hash -cne (Get-FileHash $secondImage -Algorithm SHA256).Hash) { throw 'Equivalent canonical source paths produced different images.' }

$fuzzSource = Join-Path $sourceRoot 'fuzz.rbplz'
$fuzzBinary = Join-Path $testRoot 'compiler-fuzz-sanitize.exe'
$fuzzBuild = @('cc', '-std=c17', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fno-omit-frame-pointer', '-fsanitize=address,undefined', '-I', $nativeRoot, '-target', 'x86_64-windows-gnu', (Join-Path $nativeRoot 'rbplz_core.c'), (Join-Path $nativeRoot 'rbplz_frontend.c'), (Join-Path $projectRoot 'tests\native_compiler_fuzz_tests.c'), '-o', $fuzzBinary)
& $zig @fuzzBuild
if ($LASTEXITCODE -ne 0) { throw 'The compiler fuzz harness did not build.' }
$environment = @{ ASAN_OPTIONS = 'detect_leaks=1:halt_on_error=1'; UBSAN_OPTIONS = 'halt_on_error=1:print_stacktrace=1' }
$result = Invoke-Captured $fuzzBinary @($fuzzSource, $sourceRoot, $FuzzIterations.ToString()) $environment
if ($result.ExitCode -ne 0) { throw "Compiler fuzzing failed: $($result.Error)" }
if ($result.Error -match 'AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer|SUMMARY:') { throw "Sanitizer finding: $($result.Error)" }

Write-Host "Compiler confinement, hostile-input, deterministic-build, and $FuzzIterations sanitizer fuzz cases passed."
