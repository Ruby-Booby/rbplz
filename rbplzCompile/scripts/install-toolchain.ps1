$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$toolRoot = Join-Path $projectRoot '.tools'
$version = '0.16.0'
$folder = Join-Path $toolRoot "zig-x86_64-windows-$version"
$executable = Join-Path $folder 'zig.exe'
if (Test-Path -LiteralPath $executable) {
    Write-Host "Native cross-compiler already installed at $folder"
    exit 0
}

$archive = Join-Path ([System.IO.Path]::GetTempPath()) "zig-x86_64-windows-$version.zip"
$address = "https://ziglang.org/download/$version/zig-x86_64-windows-$version.zip"
New-Item -ItemType Directory -Force -Path $toolRoot | Out-Null
Invoke-WebRequest -Uri $address -OutFile $archive
Expand-Archive -LiteralPath $archive -DestinationPath $toolRoot -Force
if (!(Test-Path -LiteralPath $executable)) {
    throw 'The native cross-compiler installation did not produce the expected executable.'
}
Write-Host "Installed native cross-compiler at $folder"
