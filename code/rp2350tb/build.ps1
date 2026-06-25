param(
    [string]$Board = "pico2",
    [string]$PicoSdkPath = "",
    [ValidateSet("auto", "rp2040", "rp2350-arm-s", "rp2350-riscv")]
    [string]$Uf2Family = "auto",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$project = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $project "build/$Board"

if ($PicoSdkPath -eq "") {
    if ($env:PICO_SDK_PATH) {
        $PicoSdkPath = $env:PICO_SDK_PATH
    } else {
        $candidate = "G:/agent_test_project/rpi_pico/pico-sdk"
        if (Test-Path $candidate) {
            $PicoSdkPath = $candidate
        } else {
            throw "PICO_SDK_PATH is not set and default SDK path was not found."
        }
    }
}

function Invoke-Checked {
    param([string[]]$CommandLine)
    & $CommandLine[0] @($CommandLine[1..($CommandLine.Length - 1)])
    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code $LASTEXITCODE`: $($CommandLine -join ' ')"
    }
}

if ($Clean -and (Test-Path $buildDir)) {
    Remove-Item -LiteralPath $buildDir -Recurse -Force
}

if ($Uf2Family -eq "auto") {
    if ($Board -like "*pico2*" -or $Board -like "*rp2350*") {
        $Uf2Family = "rp2350-arm-s"
    } else {
        $Uf2Family = "rp2040"
    }
}

Invoke-Checked @("cmake", "-S", $project, "-B", $buildDir, "-G", "Ninja", "-DPICO_SDK_PATH=$PicoSdkPath", "-DPICO_BOARD=$Board", "-DPICO_NO_PICOTOOL=1")
Invoke-Checked @("cmake", "--build", $buildDir)
Invoke-Checked @("python", "$project/tools/bin2uf2.py", "--family", $Uf2Family, "$buildDir/parallel_tx_hid.bin", "$buildDir/parallel_tx_hid.uf2")

Write-Host ""
Write-Host "Build complete:"
Write-Host "  $buildDir/parallel_tx_hid.uf2"
Write-Host "Board: $Board"
Write-Host "UF2 family: $Uf2Family"
Write-Host "PICO_SDK_PATH: $PicoSdkPath"
