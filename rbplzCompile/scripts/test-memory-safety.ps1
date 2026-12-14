param([switch] $SkipSanitizers)

$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$toolRoot = Join-Path $projectRoot '.tools'
$zigRoot = Get-ChildItem -LiteralPath $toolRoot -Directory -Filter 'zig-x86_64-windows-*' |
    Sort-Object Name -Descending |
    Select-Object -First 1
if ($null -eq $zigRoot) { throw 'The native compiler toolchain is missing.' }
$zig = Join-Path $zigRoot.FullName 'zig.exe'
$compiler = Join-Path $projectRoot 'artifacts\rbplzc.exe'
$nativeRoot = Join-Path $projectRoot 'src\native'
$testRoot = Join-Path $toolRoot 'native-build\memory-safety'
$sourceRoot = Join-Path $testRoot 'sources'
New-Item -ItemType Directory -Force -Path $testRoot, $sourceRoot | Out-Null

function Invoke-Captured {
    param(
        [Parameter(Mandatory)] [string] $Executable,
        [Parameter(Mandatory)] [AllowEmptyCollection()] [string[]] $Arguments,
        [hashtable] $Environment = @{}
    )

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
    if (!$process.WaitForExit(120000)) {
        $process.Kill($true)
        throw "Process timed out: $Executable"
    }
    $process.WaitForExit()
    $result = [pscustomobject]@{
        ExitCode = $process.ExitCode
        Output = $outputTask.GetAwaiter().GetResult().Trim()
        Error = $errorTask.GetAwaiter().GetResult().Trim()
    }
    $process.Dispose()
    return $result
}

function Assert-Result {
    param(
        [Parameter(Mandatory)] $Result,
        [Parameter(Mandatory)] [int] $ExitCode,
        [string] $Output,
        [string] $ErrorContains
    )
    if ($Result.ExitCode -ne $ExitCode) { throw "Expected exit $ExitCode, received $($Result.ExitCode). Error: $($Result.Error)" }
    if ($PSBoundParameters.ContainsKey('Output') -and $Result.Output -cne $Output) { throw "Unexpected output '$($Result.Output)'." }
    if ($PSBoundParameters.ContainsKey('ErrorContains') -and !$Result.Error.Contains($ErrorContains, [StringComparison]::Ordinal)) { throw "Expected error text '$ErrorContains', received '$($Result.Error)'." }
    if ($Result.Error -match 'AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer|SUMMARY:') { throw "Sanitizer finding: $($Result.Error)" }
}

function Write-TestSource {
    param([string] $Name, [string] $Text)
    $path = Join-Path $sourceRoot ($Name + '.rbplz')
    [System.IO.File]::WriteAllText($path, $Text, [System.Text.UTF8Encoding]::new($false))
    return $path
}

function Build-NormalProgram {
    param([string] $Name, [string] $Source)
    $output = Join-Path $testRoot ($Name + '.exe')
    $result = Invoke-Captured -Executable $compiler -Arguments @('build', $Source, '-o', $output, '--target', 'win-x64')
    Assert-Result -Result $result -ExitCode 0
    return $output
}

function Write-PackagedProgram {
    param([string] $Runner, [string] $Image, [string] $Destination)
    $runnerBytes = [System.IO.File]::ReadAllBytes($Runner)
    $imageBytes = [System.IO.File]::ReadAllBytes($Image)
    $stream = [System.IO.File]::Open($Destination, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write, [System.IO.FileShare]::None)
    try {
        $stream.Write($runnerBytes)
        $stream.Write($imageBytes)
        $stream.Write([System.BitConverter]::GetBytes([long]$imageBytes.Length))
        $stream.Write([System.Text.Encoding]::ASCII.GetBytes('RBPLZEND'))
    } finally {
        $stream.Dispose()
    }
}

$valid = Write-TestSource -Name 'copy_stress' -Text @'
base = [1, 2, "three"]
index = 0
when(index << 2000) <
    changed = base
    changed[0] = index
    index+++
>
pr(base)
'@
$negative = Write-TestSource -Name 'negative_index' -Text @'
values = [1]
pr(values[-1])
'@
$empty = Write-TestSource -Name 'empty_index' -Text @'
values = []
pr(values[0])
'@
$huge = Write-TestSource -Name 'huge_index' -Text @'
values = [1]
pr(values[999999999999999999999999999999999999999])
'@
$split = Write-TestSource -Name 'split_limit' -Text @'
value = "a"
value --(1) rest
'@

$normalCases = @(
    [pscustomobject]@{ Name = 'copy_stress'; Source = $valid; Exit = 0; Output = '[1, 2, "three"]'; Error = $null },
    [pscustomobject]@{ Name = 'negative_index'; Source = $negative; Exit = 1; Output = ''; Error = 'Index is outside the supported range.' },
    [pscustomobject]@{ Name = 'empty_index'; Source = $empty; Exit = 1; Output = ''; Error = 'Array index is outside its bounds.' },
    [pscustomobject]@{ Name = 'huge_index'; Source = $huge; Exit = 1; Output = ''; Error = 'Index is outside the supported range.' },
    [pscustomobject]@{ Name = 'split_limit'; Source = $split; Exit = 1; Output = ''; Error = 'Split position is outside the string.' }
)

foreach ($case in $normalCases) {
    $program = Build-NormalProgram -Name $case.Name -Source $case.Source
    $result = Invoke-Captured -Executable $program -Arguments @()
    if ($null -eq $case.Error) { Assert-Result -Result $result -ExitCode $case.Exit -Output $case.Output }
    else { Assert-Result -Result $result -ExitCode $case.Exit -Output $case.Output -ErrorContains $case.Error }
}

$nativeTest = Join-Path $testRoot 'native-memory-tests.exe'
& $zig cc -std=c17 -O2 -Wall -Wextra -Werror -I $nativeRoot -target x86_64-windows-gnu (Join-Path $nativeRoot 'rbplz_core.c') (Join-Path $nativeRoot 'rbplz_runtime.c') (Join-Path $projectRoot 'tests\native_memory_tests.c') -ladvapi32 -o $nativeTest
if ($LASTEXITCODE -ne 0) { throw 'Native memory boundary test build failed.' }
$atomicOutput = Join-Path $testRoot 'atomic-output.bin'
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('normal', $atomicOutput)) -ExitCode 0 -Output ''
if (Test-Path -LiteralPath $atomicOutput) { throw 'Atomic write test left its output behind.' }
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('overflow-add')) -ExitCode 1 -Output '' -ErrorContains 'memory size limit exceeded'
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('overflow-array')) -ExitCode 1 -Output '' -ErrorContains 'memory size limit exceeded'
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('oversized-buffer')) -ExitCode 1 -Output '' -ErrorContains 'memory size limit exceeded'
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('oversized-string')) -ExitCode 1 -Output '' -ErrorContains 'memory size limit exceeded'
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('oversized-runtime-array')) -ExitCode 0 -Output '' -ErrorContains 'invalid operands'
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('instruction-limit')) -ExitCode 0 -Output '' -ErrorContains 'instruction execution limit'
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('call-depth-limit')) -ExitCode 0 -Output '' -ErrorContains 'call-depth limit'
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('stack-limit')) -ExitCode 0 -Output '' -ErrorContains 'stack limit'
Assert-Result -Result (Invoke-Captured -Executable $nativeTest -Arguments @('invalid-limits')) -ExitCode 0 -Output '' -ErrorContains 'invalid runtime limits'

if (!$SkipSanitizers) {
    $sanitizerFlags = @('cc', '-std=c17', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fno-omit-frame-pointer', '-fsanitize=address,undefined', '-target', 'x86_64-windows-gnu')
    $sanitizerEnvironment = @{
        ASAN_OPTIONS = 'detect_leaks=1:halt_on_error=1'
        UBSAN_OPTIONS = 'halt_on_error=1:print_stacktrace=1'
    }
    $sanitizedCompiler = Join-Path $testRoot 'rbplzc-sanitize.exe'
    $sanitizedRunner = Join-Path $testRoot 'runner-sanitize.exe'
    & $zig @sanitizerFlags (Join-Path $nativeRoot 'rbplz_core.c') (Join-Path $nativeRoot 'rbplz_frontend.c') (Join-Path $nativeRoot 'rbplz_compiler.c') -o $sanitizedCompiler
    if ($LASTEXITCODE -ne 0) { throw 'Sanitized compiler build failed.' }
    & $zig @sanitizerFlags (Join-Path $nativeRoot 'rbplz_core.c') (Join-Path $nativeRoot 'rbplz_runtime.c') (Join-Path $nativeRoot 'rbplz_runner.c') -ladvapi32 -o $sanitizedRunner
    if ($LASTEXITCODE -ne 0) { throw 'Sanitized runner build failed.' }

    $compilerResult = Invoke-Captured -Executable $sanitizedCompiler -Arguments @('check', (Join-Path $projectRoot 'examples\sample.rbplz')) -Environment $sanitizerEnvironment
    Assert-Result -Result $compilerResult -ExitCode 0

    foreach ($case in $normalCases) {
        $image = Join-Path $testRoot ($case.Name + '-sanitize.rbx')
        $program = Join-Path $testRoot ($case.Name + '-sanitize.exe')
        $compileResult = Invoke-Captured -Executable $sanitizedCompiler -Arguments @('image', $case.Source, '-o', $image) -Environment $sanitizerEnvironment
        Assert-Result -Result $compileResult -ExitCode 0
        Write-PackagedProgram -Runner $sanitizedRunner -Image $image -Destination $program
        $result = Invoke-Captured -Executable $program -Arguments @() -Environment $sanitizerEnvironment
        if ($null -eq $case.Error) { Assert-Result -Result $result -ExitCode $case.Exit -Output $case.Output }
        else { Assert-Result -Result $result -ExitCode $case.Exit -Output $case.Output -ErrorContains $case.Error }
    }
}

if ($SkipSanitizers) {
    Write-Host 'Native memory limits, failure paths, and copy-on-write stress gates passed; sanitizer execution was skipped.'
} else {
    Write-Host 'Native memory limits, failure paths, copy-on-write stress, ASan, and UBSan gates passed.'
}
