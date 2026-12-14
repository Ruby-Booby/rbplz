param(
    [ValidateRange(3, 1000)] [int] $Iterations = 10,
    [string] $OutputPath
)

$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$compiler = Join-Path $projectRoot 'artifacts\rbplzc.exe'
$sample = Join-Path $projectRoot 'examples\sample.rbplz'
$benchmarkSource = Join-Path $projectRoot 'tests\benchmark.rbplz'
$toolRoot = Join-Path $projectRoot '.tools'
$benchmarkRoot = Join-Path $toolRoot 'native-build\phase1-benchmark'
$benchmarkProgram = Join-Path $benchmarkRoot 'benchmark.exe'
$benchmarkImage = Join-Path $benchmarkRoot 'sample.rbx'

if (!(Test-Path -LiteralPath $compiler)) {
    throw 'The Windows compiler artifact is missing. Run scripts\build-compiler.ps1 first.'
}

New-Item -ItemType Directory -Force -Path $benchmarkRoot | Out-Null

function Invoke-MeasuredProcess {
    param(
        [Parameter(Mandatory)] [string] $Executable,
        [Parameter(Mandatory)] [AllowEmptyCollection()] [string[]] $Arguments
    )

    $startInfo = [System.Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $Executable
    $startInfo.WorkingDirectory = $projectRoot
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    foreach ($argument in $Arguments) { [void]$startInfo.ArgumentList.Add($argument) }

    $process = [System.Diagnostics.Process]::new()
    $process.StartInfo = $startInfo
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    [void]$process.Start()
    $outputTask = $process.StandardOutput.ReadToEndAsync()
    $errorTask = $process.StandardError.ReadToEndAsync()
    $peakWorkingSet = 0L
    while (!$process.WaitForExit(1)) {
        $process.Refresh()
        $peakWorkingSet = [Math]::Max($peakWorkingSet, [Math]::Max($process.WorkingSet64, $process.PeakWorkingSet64))
    }
    $process.WaitForExit()
    $clock.Stop()
    $output = $outputTask.GetAwaiter().GetResult()
    $errorOutput = $errorTask.GetAwaiter().GetResult()
    $result = [pscustomobject]@{
        ExitCode = $process.ExitCode
        Milliseconds = $clock.Elapsed.TotalMilliseconds
        PeakWorkingSetMiB = $peakWorkingSet / 1MB
        Output = $output.Trim()
        Error = $errorOutput.Trim()
    }
    $process.Dispose()
    return $result
}

function Measure-Case {
    param(
        [Parameter(Mandatory)] [string] $Name,
        [Parameter(Mandatory)] [string] $Executable,
        [Parameter(Mandatory)] [AllowEmptyCollection()] [string[]] $Arguments,
        [string] $ExpectedOutput
    )

    $warmup = Invoke-MeasuredProcess -Executable $Executable -Arguments $Arguments
    if ($warmup.ExitCode -ne 0) { throw "$Name warmup failed: $($warmup.Error)" }
    if ($PSBoundParameters.ContainsKey('ExpectedOutput') -and $warmup.Output -ne $ExpectedOutput) {
        throw "$Name produced '$($warmup.Output)' instead of '$ExpectedOutput'."
    }

    $samples = for ($index = 0; $index -lt $Iterations; $index++) {
        $sampleResult = Invoke-MeasuredProcess -Executable $Executable -Arguments $Arguments
        if ($sampleResult.ExitCode -ne 0) { throw "$Name failed: $($sampleResult.Error)" }
        if ($PSBoundParameters.ContainsKey('ExpectedOutput') -and $sampleResult.Output -ne $ExpectedOutput) {
            throw "$Name produced '$($sampleResult.Output)' instead of '$ExpectedOutput'."
        }
        $sampleResult
    }

    $times = @($samples.Milliseconds | Sort-Object)
    $p95Index = [Math]::Max(0, [Math]::Ceiling($times.Count * 0.95) - 1)
    $middle = [Math]::Floor($times.Count / 2)
    $median = if (($times.Count % 2) -eq 0) { ($times[$middle - 1] + $times[$middle]) / 2 } else { $times[$middle] }
    return [pscustomobject]@{
        Name = $Name
        Iterations = $Iterations
        MinimumMilliseconds = [Math]::Round($times[0], 3)
        MedianMilliseconds = [Math]::Round($median, 3)
        P95Milliseconds = [Math]::Round($times[$p95Index], 3)
        MaximumMilliseconds = [Math]::Round($times[-1], 3)
        MaximumPeakWorkingSetMiB = [Math]::Round(($samples.PeakWorkingSetMiB | Measure-Object -Maximum).Maximum, 3)
    }
}

$initialBuild = Invoke-MeasuredProcess -Executable $compiler -Arguments @('build', $benchmarkSource, '-o', $benchmarkProgram, '--target', 'win-x64')
if ($initialBuild.ExitCode -ne 0) { throw "Benchmark program build failed: $($initialBuild.Error)" }

$results = @(
    Measure-Case -Name 'check-sample' -Executable $compiler -Arguments @('check', $sample)
    Measure-Case -Name 'image-sample' -Executable $compiler -Arguments @('image', $sample, '-o', $benchmarkImage)
    Measure-Case -Name 'build-benchmark' -Executable $compiler -Arguments @('build', $benchmarkSource, '-o', $benchmarkProgram, '--target', 'win-x64')
    Measure-Case -Name 'run-100000-additions' -Executable $benchmarkProgram -Arguments @() -ExpectedOutput '4999950000'
)

$operatingSystem = Get-CimInstance Win32_OperatingSystem
$processor = Get-CimInstance Win32_Processor | Select-Object -First 1
$report = [pscustomobject]@{
    RecordedAt = [DateTimeOffset]::Now.ToString('o')
    Computer = $env:COMPUTERNAME
    OperatingSystem = $operatingSystem.Caption
    OperatingSystemVersion = $operatingSystem.Version
    Processor = $processor.Name
    LogicalProcessors = $processor.NumberOfLogicalProcessors
    MemoryGiB = [Math]::Round($operatingSystem.TotalVisibleMemorySize / 1MB, 2)
    CompilerSha256 = (Get-FileHash -LiteralPath $compiler -Algorithm SHA256).Hash
    Results = $results
}

$json = $report | ConvertTo-Json -Depth 5
if (![string]::IsNullOrWhiteSpace($OutputPath)) {
    $fullOutput = [System.IO.Path]::GetFullPath($OutputPath)
    [System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($fullOutput)) | Out-Null
    [System.IO.File]::WriteAllText($fullOutput, $json + [Environment]::NewLine, [System.Text.UTF8Encoding]::new($false))
}
$json
