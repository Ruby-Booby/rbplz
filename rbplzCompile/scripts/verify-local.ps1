param([switch] $SkipBuild, [switch] $SkipSanitizers)

$ErrorActionPreference = 'Stop'

if (!$SkipBuild) { & (Join-Path $PSScriptRoot 'build-compiler.ps1') }
& (Join-Path $PSScriptRoot 'test-compiler.ps1') -SkipBuild
& (Join-Path $PSScriptRoot 'test-compiler-security.ps1')
& (Join-Path $PSScriptRoot 'test-hot-reload-security.ps1')
& (Join-Path $PSScriptRoot 'test-memory-safety.ps1') -SkipSanitizers:$SkipSanitizers
if (!$SkipSanitizers) { & (Join-Path $PSScriptRoot 'test-bytecode-security.ps1') }

Write-Host 'All local Windows compiler and runtime regression gates passed.'
Write-Warning 'Linux artifacts were cross-built but not executed because this machine has no Linux environment.'
