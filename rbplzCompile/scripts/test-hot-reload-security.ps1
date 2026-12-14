$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$toolRoot = Join-Path $projectRoot '.tools'
$zigRoot = Get-ChildItem -LiteralPath $toolRoot -Directory -Filter 'zig-x86_64-windows-*' |
    Sort-Object Name -Descending |
    Select-Object -First 1
if ($null -eq $zigRoot) { throw 'The native compiler toolchain is missing.' }
$zig = Join-Path $zigRoot.FullName 'zig.exe'
$nativeRoot = Join-Path $projectRoot 'src\native'
$testRoot = Join-Path $toolRoot 'native-build\hot-reload-security'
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
    if (!$process.WaitForExit(30000)) { $process.Kill($true); throw "Timed out: $Executable" }
    $process.WaitForExit()
    $output = $outputTask.GetAwaiter().GetResult()
    $errorOutput = $errorTask.GetAwaiter().GetResult()
    if ($process.ExitCode -ne 0) { throw "Hot-reload test failed with exit $($process.ExitCode): $errorOutput$output" }
    $process.Dispose()
}

function Start-TestServer {
    param([string] $Executable, [string] $Mode, [string] $Token = '')
    $start = [System.Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $Executable
    $start.WorkingDirectory = $projectRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    [void]$start.ArgumentList.Add($Mode)
    if ([string]::IsNullOrEmpty($Token)) { [void]$start.Environment.Remove('RBPLZ_UPDATE_TOKEN') }
    else { $start.Environment['RBPLZ_UPDATE_TOKEN'] = $Token }
    $process = [System.Diagnostics.Process]::new()
    $process.StartInfo = $start
    [void]$process.Start()
    return $process
}

function Stop-TestServer {
    param([System.Diagnostics.Process] $Process)
    if (!$Process.HasExited) { $Process.Kill($true); $Process.WaitForExit() }
    $Process.Dispose()
}

function Start-TestClient {
    param([string] $Executable, [string] $Token, [string] $Mode)
    $start = [System.Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $Executable
    $start.WorkingDirectory = $projectRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($argument in @('client', $Token, $Mode)) { [void]$start.ArgumentList.Add($argument) }
    $process = [System.Diagnostics.Process]::new()
    $process.StartInfo = $start
    [void]$process.Start()
    return $process
}

$source = Join-Path $projectRoot 'tests\native_hot_reload_tests.c'
$testExecutable = Join-Path $testRoot 'hot-reload-tests.exe'
& $zig cc -std=c17 -O2 -Wall -Wextra -Werror -I $nativeRoot -target x86_64-windows-gnu `
    (Join-Path $nativeRoot 'rbplz_core.c') (Join-Path $nativeRoot 'rbplz_runtime.c') $source -ladvapi32 -o $testExecutable
if ($LASTEXITCODE -ne 0) { throw 'Native hot-reload security test build failed.' }

$programSource = Join-Path $testRoot 'package-test.rbplz'
[System.IO.File]::WriteAllText($programSource, "value=1`npr(value)`n", [System.Text.Encoding]::ASCII)
$normalPackage = Join-Path $testRoot 'normal.exe'
$hotPackage = Join-Path $testRoot 'hot.exe'
& $compiler build $programSource -o $normalPackage
if ($LASTEXITCODE -ne 0) { throw 'Normal package build failed.' }
& $compiler build $programSource -o $hotPackage --hot-reload
if ($LASTEXITCODE -ne 0) { throw 'Hot-reload package build failed.' }

$normalBytes = [System.IO.File]::ReadAllBytes($normalPackage)
$hotBytes = [System.IO.File]::ReadAllBytes($hotPackage)
$normalLength = [System.BitConverter]::ToInt64($normalBytes, $normalBytes.Length - 16)
$hotLength = [System.BitConverter]::ToInt64($hotBytes, $hotBytes.Length - 16)
if ($normalLength -le 0) { throw 'A normal package was unexpectedly marked for hot reload.' }
if ($hotLength -ge 0) { throw 'An opted-in package was not marked for hot reload.' }
Invoke-Checked -Executable $normalPackage -Arguments @()

$missingToken = Start-TestServer -Executable $testExecutable -Mode 'missing-token'
if (!$missingToken.WaitForExit(5000)) { Stop-TestServer $missingToken; throw 'A hot-reload runtime started without a token.' }
if ($missingToken.ExitCode -eq 0) { $missingToken.Dispose(); throw 'A hot-reload runtime accepted a missing token.' }
$missingToken.Dispose()

$watchStart = [System.Diagnostics.ProcessStartInfo]::new()
$watchStart.FileName = $compiler
$watchStart.WorkingDirectory = $projectRoot
$watchStart.UseShellExecute = $false
$watchStart.CreateNoWindow = $true
$watchStart.RedirectStandardOutput = $true
$watchStart.RedirectStandardError = $true
[void]$watchStart.ArgumentList.Add('watch')
[void]$watchStart.ArgumentList.Add($programSource)
[void]$watchStart.Environment.Remove('RBPLZ_UPDATE_TOKEN')
$watch = [System.Diagnostics.Process]::new()
$watch.StartInfo = $watchStart
[void]$watch.Start()
if (!$watch.WaitForExit(5000)) { $watch.Kill($true); throw 'Watch did not reject a missing token.' }
if ($watch.ExitCode -ne 2) { throw "Watch returned $($watch.ExitCode) instead of rejecting a missing token." }
$watch.Dispose()

$token = '0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef'
$production = Start-TestServer -Executable $testExecutable -Mode 'server-production'
try { Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'absent') }
finally { Stop-TestServer $production }

$server = Start-TestServer -Executable $testExecutable -Mode 'server' -Token $token
try {
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'permissions')
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'wrong-token')
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'malformed')
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'entry')
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'duplicate')
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'mixed')
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'wrong-program')
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'partial')
    $clients = 1..6 | ForEach-Object { Start-TestClient -Executable $testExecutable -Token $token -Mode 'race' }
    $raceResults = @()
    foreach ($client in $clients) {
        if (!$client.WaitForExit(15000)) { $client.Kill($true); throw 'A simultaneous update client timed out.' }
        $output = $client.StandardOutput.ReadToEnd().Trim()
        $errorOutput = $client.StandardError.ReadToEnd()
        if ($client.ExitCode -ne 0) { throw "A simultaneous update client failed: $errorOutput" }
        $raceResults += $output
        $client.Dispose()
    }
    if (($raceResults | Where-Object { $_ -eq '1' }).Count -ne 1 -or ($raceResults | Where-Object { $_ -eq '0' }).Count -ne 5) {
        throw "Simultaneous stale-update protection returned unexpected results: $($raceResults -join ', ')"
    }
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'stall')
    Invoke-Checked -Executable $testExecutable -Arguments @('client', $token, 'stale')
} finally {
    Stop-TestServer $server
}

Write-Host 'Authenticated local hot reload passed default-off, endpoint-permission, credential, malformed-input, partial-I/O, timeout, simultaneous-update, rollback, and atomic-validation tests.'
