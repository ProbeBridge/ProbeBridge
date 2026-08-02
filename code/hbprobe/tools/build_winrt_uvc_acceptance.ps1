param(
    [string]$OutputPath = ""
)

$ErrorActionPreference = "Stop"

$sourcePath = Join-Path $PSScriptRoot "winrt_uvc_acceptance.cs"
if (-not (Test-Path -LiteralPath $sourcePath)) {
    throw "Source file not found: $sourcePath"
}

if ([string]::IsNullOrWhiteSpace($OutputPath)) {
    $OutputPath = Join-Path $PSScriptRoot "winrt_uvc_acceptance.exe"
}
$OutputPath = [System.IO.Path]::GetFullPath($OutputPath)
$outputDirectory = Split-Path -Parent $OutputPath
if (-not (Test-Path -LiteralPath $outputDirectory)) {
    New-Item -ItemType Directory -Path $outputDirectory | Out-Null
}

$frameworkDirectory = Join-Path $env:WINDIR "Microsoft.NET\Framework64\v4.0.30319"
$compilerPath = Join-Path $frameworkDirectory "csc.exe"
if (-not (Test-Path -LiteralPath $compilerPath)) {
    $frameworkDirectory = Join-Path $env:WINDIR "Microsoft.NET\Framework\v4.0.30319"
    $compilerPath = Join-Path $frameworkDirectory "csc.exe"
}
if (-not (Test-Path -LiteralPath $compilerPath)) {
    throw "The .NET Framework C# compiler was not found"
}

$metadataDirectory = Join-Path $env:WINDIR "System32\WinMetadata"
$metadataFiles = @(Get-ChildItem -LiteralPath $metadataDirectory -Filter "*.winmd" |
    Sort-Object FullName)
if ($metadataFiles.Count -eq 0) {
    throw "Windows Runtime metadata was not found under $metadataDirectory"
}

$references = @(
    (Join-Path $frameworkDirectory "System.Runtime.dll"),
    (Join-Path $frameworkDirectory "System.ObjectModel.dll"),
    (Join-Path $frameworkDirectory "System.Runtime.InteropServices.dll"),
    (Join-Path $frameworkDirectory "System.Runtime.InteropServices.WindowsRuntime.dll")
)
foreach ($reference in $references) {
    if (-not (Test-Path -LiteralPath $reference)) {
        throw "Required framework reference was not found: $reference"
    }
}

$compilerArguments = @(
    "/nologo",
    "/target:exe",
    "/platform:x64",
    "/optimize+",
    "/warn:4",
    "/out:$OutputPath"
)
foreach ($reference in $references) {
    $compilerArguments += "/reference:$reference"
}
foreach ($metadataFile in $metadataFiles) {
    $compilerArguments += "/reference:$($metadataFile.FullName)"
}
$compilerArguments += $sourcePath

& $compilerPath @compilerArguments
if ($LASTEXITCODE -ne 0) {
    throw "C# compilation failed with exit code $LASTEXITCODE"
}

Write-Output $OutputPath
