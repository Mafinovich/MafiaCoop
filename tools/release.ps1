<#
Makes what is given out: MafiaCoop.exe, the launcher with the mod inside, and update.txt, the signed note by which older
launchers find and check it. Nothing is published: put both files where UpdateSource (launcher/MafiaCoopLauncher.csproj) points.

  .\tools\release.ps1 -NewKey          # once: the key the updates are signed with
  .\tools\release.ps1                  # -> build\release; first raise the version in src\client\version.h
  .\tools\release.ps1 -Source https://... -Out C:\somewhere

The private key stays out of the repository, in the user's folder. Keep a copy: without it the launchers people already have
will not take an update. Whoever has it can send them any program, so it is never published or sent.
-PublicKey, -Source: for tests, another key and source than the project's.
#>
param(
    [switch]$NewKey,
    [string]$Key = "$env:USERPROFILE\.mafiacoop\update_key.private.xml",
    [string]$PublicKey = "",
    [string]$Source = "",
    [string]$Out = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $PublicKey) { $PublicKey = Join-Path $root "launcher\update_key.xml" }
if (-not $Out) { $Out = Join-Path $root "build\release" }
Add-Type -AssemblyName System.Core

if ($NewKey) {
    if ((Test-Path $Key) -or (Test-Path $PublicKey)) { throw "there is a key already: $Key, $PublicKey" }
    $rsa = New-Object System.Security.Cryptography.RSACng 3072
    New-Item -ItemType Directory -Force (Split-Path $Key) | Out-Null
    [IO.File]::WriteAllText($Key, $rsa.ToXmlString($true))
    [IO.File]::WriteAllText($PublicKey, $rsa.ToXmlString($false))
    Write-Host "private key, keep a copy: $Key"
    Write-Host "public key, for the launcher: $PublicKey"
    return
}
if (-not (Test-Path $Key) -or -not (Test-Path $PublicKey)) { throw "no key to sign with, make one first: release.ps1 -NewKey" }

# Not in the public sources (NOTICE.txt); without them a player's game would go back to its own Russian letters
if (-not (Test-Path (Join-Path $root "assets\fonts.zip"))) { Write-Warning "assets\fonts.zip is missing: the launcher will carry no Russian fonts" }

function Find-CMake {
    $command = Get-Command cmake -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    $found = Get-Item "${env:ProgramFiles(x86)}\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "$env:ProgramFiles\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if (-not $found) { throw "cmake not found" }
    return $found.FullName
}

# The mod, then the launcher around it. Neither goes into MafiaDev: a game may be running there
$build = Join-Path $root "build\release_mod"
$cmake = Find-CMake
& $cmake -S $root -B $build -G "Visual Studio 17 2022" -A Win32 "-DMAFIA_DEV_DIR=$build\dev" | Out-Null
if ($LASTEXITCODE -ne 0) { throw "cmake failed" }
& $cmake --build $build --config RelWithDebInfo | Select-String "error" | ForEach-Object { $_.Line }
if ($LASTEXITCODE -ne 0) { throw "the mod did not build" }
$mod = Join-Path $build "src\client\RelWithDebInfo\MafiaCoop.asi"
$arguments = @("build", (Join-Path $root "launcher\MafiaCoopLauncher.csproj"), "-c", "Release", "-v", "q", "-nologo", "-o", "$build\launcher",
    "-p:Mod=$mod", "-p:UpdateKey=$PublicKey", "-p:NoDev=1")
if ($Source) { $arguments += "-p:UpdateSource=$Source" }
& dotnet @arguments
if ($LASTEXITCODE -ne 0) { throw "the launcher did not build" }

$launcher = "$build\launcher\MafiaCoop.exe"
$version = (Get-Item $launcher).VersionInfo.FileVersion
$modVersion = (Get-Item $mod).VersionInfo
$numbers = "$($modVersion.FileMajorPart).$($modVersion.FileMinorPart).$($modVersion.FileBuildPart).$($modVersion.FilePrivatePart)"
if ($version -ne $numbers) { throw "the launcher is $version and the mod $numbers : see src\client\version.h, both lines" }

New-Item -ItemType Directory -Force $Out | Out-Null
Copy-Item $launcher $Out -Force
$file = Get-Item (Join-Path $Out "MafiaCoop.exe")
$text = "version=$version`nsize=$($file.Length)`nsha256=$((Get-FileHash $file -Algorithm SHA256).Hash.ToLower())`n"
$rsa = New-Object System.Security.Cryptography.RSACng
$rsa.FromXmlString([IO.File]::ReadAllText($Key))
$signature = $rsa.SignData([Text.Encoding]::UTF8.GetBytes($text), [Security.Cryptography.HashAlgorithmName]::SHA256,
    [Security.Cryptography.RSASignaturePadding]::Pkcs1)
[IO.File]::WriteAllText((Join-Path $Out "update.txt"), $text + "signature=" + [Convert]::ToBase64String($signature) + "`n")
Write-Host "$version -> $Out"
