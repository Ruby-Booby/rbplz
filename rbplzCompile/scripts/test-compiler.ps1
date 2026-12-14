param([switch] $SkipBuild)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
if (!$SkipBuild) { & (Join-Path $PSScriptRoot 'build-compiler.ps1') }

$compiler = Join-Path $projectRoot 'artifacts\rbplzc.exe'
$sample = Join-Path $projectRoot 'examples\sample.rbplz'
$toolRoot = Join-Path $projectRoot '.tools'
$testRoot = Join-Path $toolRoot 'native-build\compiler-gate'
$language = Join-Path $projectRoot 'tests\language.rbplz'
$expected = (Get-Content -LiteralPath (Join-Path $projectRoot 'tests\language.expected') -Raw).Replace("`r`n", "`n").TrimEnd("`n")
$windowsProgram = Join-Path $testRoot 'language.exe'
$linuxProgram = Join-Path $testRoot 'language-linux'
$image = Join-Path $testRoot 'language.rbx'
New-Item -ItemType Directory -Force -Path $testRoot | Out-Null

& $compiler check $sample
if ($LASTEXITCODE -ne 0) { throw 'The native compiler rejected the sample project.' }
& $compiler check (Join-Path $projectRoot 'tests\imports\main.rbplz')
if ($LASTEXITCODE -ne 0) { throw 'The native compiler import test failed.' }

& $compiler check (Join-Path $projectRoot 'tests\invalid.rbplz') 2>$null
if ($LASTEXITCODE -eq 0) { throw 'The native compiler accepted an unknown local variable.' }

& $compiler image $language -o $image
if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $image)) { throw 'The native compiler did not produce the language-test image.' }
$imageHeader = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($image), 0, 4)
if ($imageHeader -ne 'RBX2') { throw 'The compiler did not emit the native RBX2 image format.' }

& $compiler build $language -o $windowsProgram --target win-x64
if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $windowsProgram)) { throw 'The native Windows executable build failed.' }
$actual = ((& $windowsProgram) -join "`n").TrimEnd("`n")
if ($LASTEXITCODE -ne 0 -or $actual -cne $expected) { throw "The native runtime output was incorrect.`nExpected:`n$expected`nActual:`n$actual" }

& $compiler build $language -o $linuxProgram --target linux-x64
if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $linuxProgram)) { throw 'The native Linux executable build failed.' }
$linuxHeader = [System.IO.File]::ReadAllBytes($linuxProgram)[0..3]
if ([Convert]::ToHexString($linuxHeader) -ne '7F454C46') { throw 'The Linux program is not a native ELF executable.' }

$csharp = Get-ChildItem -LiteralPath $projectRoot -Recurse -File | Where-Object { $_.Extension -in '.cs', '.csproj', '.dll' }
if ($csharp) { throw 'C# or .NET implementation files remain in the compiler folder: ' + ($csharp.FullName -join ', ') }

$textExtensions = '.c', '.h', '.md', '.txt', '.ps1', '.rbplz', '.expected', '.gitignore'
$nonAscii = foreach ($file in Get-ChildItem -LiteralPath $projectRoot -Recurse -File) {
    if ($file.Extension -in $textExtensions -or $file.Name -eq '.gitignore') {
        $bytes = [System.IO.File]::ReadAllBytes($file.FullName)
        if ($bytes.Where({ $_ -gt 127 }, 'First').Count -gt 0) { $file.FullName }
    }
}
if ($nonAscii) { throw 'Non-ASCII text remains in compiler-maintained files: ' + ($nonAscii -join ', ') }

Write-Host 'All native compiler, runtime, packaging, and English-only gates passed.'
