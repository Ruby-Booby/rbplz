$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$toolRoot = Join-Path $projectRoot '.tools'
$zig = $env:RBPLZ_ZIG
if ([string]::IsNullOrWhiteSpace($zig)) {
    $zigRoot = Get-ChildItem -LiteralPath $toolRoot -Directory -Filter 'zig-x86_64-windows-*' |
        Sort-Object Name -Descending |
        Select-Object -First 1
    if ($null -eq $zigRoot) {
        throw 'The native cross-compiler is missing. Run scripts\install-toolchain.ps1 first.'
    }
    $zig = Join-Path $zigRoot.FullName 'zig.exe'
}
if (!(Test-Path -LiteralPath $zig)) { throw 'RBPLZ_ZIG does not point to a native cross-compiler executable.' }
$nativeRoot = Join-Path $projectRoot 'src\native'
$cacheRoot = Join-Path $toolRoot 'native-build\compiler-cache'
$templateRoot = Join-Path $cacheRoot 'templates'
$artifactRoot = Join-Path $projectRoot 'artifacts'
$zigCache = Join-Path $toolRoot 'zig-cache'
$env:ZIG_GLOBAL_CACHE_DIR = Join-Path $zigCache 'global'
$env:ZIG_LOCAL_CACHE_DIR = Join-Path $zigCache 'local'

New-Item -ItemType Directory -Force -Path $templateRoot, $artifactRoot, $env:ZIG_GLOBAL_CACHE_DIR, $env:ZIG_LOCAL_CACHE_DIR | Out-Null

$common = @('-std=c17', '-O2', '-Wall', '-Wextra', '-Werror', '-fno-ident')
$core = Join-Path $nativeRoot 'rbplz_core.c'
$frontend = Join-Path $nativeRoot 'rbplz_frontend.c'
$runtime = Join-Path $nativeRoot 'rbplz_runtime.c'
$runner = Join-Path $nativeRoot 'rbplz_runner.c'
$compiler = Join-Path $nativeRoot 'rbplz_compiler.c'
$windowsRunner = Join-Path $templateRoot 'rbplz-runner.exe'
$linuxRunner = Join-Path $templateRoot 'rbplz-runner'

& $zig cc @common -target x86_64-windows-gnu $core $runtime $runner -ladvapi32 -s -o $windowsRunner
if ($LASTEXITCODE -ne 0) { throw 'The Windows runner build failed.' }
& $zig cc @common -target x86_64-linux-musl $core $runtime $runner -s -o $linuxRunner
if ($LASTEXITCODE -ne 0) { throw 'The Linux runner build failed.' }

function Write-CByteArray {
    param(
        [Parameter(Mandatory)] [string] $InputPath,
        [Parameter(Mandatory)] [string] $Name,
        [Parameter(Mandatory)] [System.IO.StreamWriter] $Writer
    )

    $bytes = [System.IO.File]::ReadAllBytes($InputPath)
    $Writer.WriteLine("static const unsigned char $Name" + '[] = {')
    $line = [System.Text.StringBuilder]::new(96)
    for ($index = 0; $index -lt $bytes.Length; $index++) {
        if (($index % 16) -eq 0) { [void]$line.Append('    ') }
        [void]$line.AppendFormat('0x{0:x2}', $bytes[$index])
        if ($index + 1 -lt $bytes.Length) { [void]$line.Append(',') }
        if (($index % 16) -eq 15 -or $index + 1 -eq $bytes.Length) {
            $Writer.WriteLine($line.ToString())
            [void]$line.Clear()
        } else {
            [void]$line.Append(' ')
        }
    }
    $Writer.WriteLine('};')
    $Writer.WriteLine("static const size_t ${Name}_length = sizeof($Name);")
}

$header = Join-Path $cacheRoot 'rbplz_templates.h'
$writer = [System.IO.StreamWriter]::new($header, $false, [System.Text.Encoding]::ASCII)
try {
    $writer.WriteLine('#ifndef RBPLZ_TEMPLATES_H')
    $writer.WriteLine('#define RBPLZ_TEMPLATES_H')
    $writer.WriteLine('#include <stddef.h>')
    Write-CByteArray -InputPath $windowsRunner -Name 'rb_windows_runner' -Writer $writer
    Write-CByteArray -InputPath $linuxRunner -Name 'rb_linux_runner' -Writer $writer
    $writer.WriteLine('#endif')
} finally {
    $writer.Dispose()
}

$windowsCompiler = Join-Path $artifactRoot 'rbplzc.exe'
$linuxCompiler = Join-Path $artifactRoot 'rbplzc-linux'
& $zig cc @common -DRBPLZ_WITH_TEMPLATES=1 -I $cacheRoot -target x86_64-windows-gnu $core $frontend $compiler -s -o $windowsCompiler
if ($LASTEXITCODE -ne 0) { throw 'The Windows compiler build failed.' }
& $zig cc @common -DRBPLZ_WITH_TEMPLATES=1 -I $cacheRoot -target x86_64-linux-musl $core $frontend $compiler -s -o $linuxCompiler
if ($LASTEXITCODE -ne 0) { throw 'The Linux compiler build failed.' }

Write-Host "Built $windowsCompiler"
Write-Host "Built $linuxCompiler"
