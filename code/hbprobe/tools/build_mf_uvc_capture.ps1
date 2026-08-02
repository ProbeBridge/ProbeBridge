param(
    [string]$OutputPath = "",
    [string]$MediaFoundationNetPath = ""
)

$ErrorActionPreference = "Stop"

$sourcePath = Join-Path $PSScriptRoot "mf_h264_capture.cs"
if (-not (Test-Path -LiteralPath $sourcePath)) {
    throw "Source file not found: $sourcePath"
}

if ([string]::IsNullOrWhiteSpace($OutputPath)) {
    $OutputPath = Join-Path $PSScriptRoot "mf_uvc_capture.exe"
}
$OutputPath = [System.IO.Path]::GetFullPath($OutputPath)
$outputDirectory = Split-Path -Parent $OutputPath
if (-not (Test-Path -LiteralPath $outputDirectory)) {
    New-Item -ItemType Directory -Path $outputDirectory | Out-Null
}

if ([string]::IsNullOrWhiteSpace($MediaFoundationNetPath)) {
    $repoRoot = Split-Path -Parent $PSScriptRoot
    $MediaFoundationNetPath = Join-Path $repoRoot `
        ".codex_tmp_mfnet\MediaFoundation.Net.dll"
}
$MediaFoundationNetPath = [System.IO.Path]::GetFullPath(
    $MediaFoundationNetPath)
if (-not (Test-Path -LiteralPath $MediaFoundationNetPath)) {
    throw "MediaFoundation.Net.dll was not found: $MediaFoundationNetPath"
}

$frameworkDirectory = Join-Path $env:WINDIR `
    "Microsoft.NET\Framework64\v4.0.30319"
$compilerPath = Join-Path $frameworkDirectory "csc.exe"
if (-not (Test-Path -LiteralPath $compilerPath)) {
    $frameworkDirectory = Join-Path $env:WINDIR `
        "Microsoft.NET\Framework\v4.0.30319"
    $compilerPath = Join-Path $frameworkDirectory "csc.exe"
}
if (-not (Test-Path -LiteralPath $compilerPath)) {
    throw "The .NET Framework C# compiler was not found"
}

$compilerArguments = @(
    "/nologo",
    "/target:exe",
    "/platform:x64",
    "/optimize+",
    "/warn:4",
    "/out:$OutputPath",
    "/reference:$MediaFoundationNetPath",
    $sourcePath
)

& $compilerPath @compilerArguments
if ($LASTEXITCODE -ne 0) {
    throw "C# compilation failed with exit code $LASTEXITCODE"
}

$runtimeDll = Join-Path $outputDirectory "MediaFoundation.Net.dll"
if (-not [System.StringComparer]::OrdinalIgnoreCase.Equals(
        $runtimeDll, $MediaFoundationNetPath)) {
    Copy-Item -LiteralPath $MediaFoundationNetPath -Destination $runtimeDll `
        -Force
}

Write-Output $OutputPath
