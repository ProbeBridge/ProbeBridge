$ErrorActionPreference = "Stop"

$ProjectDir = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$Iverilog = "C:\iverilog\bin\iverilog.exe"
$Vvp = "C:\iverilog\bin\vvp.exe"

if (!(Test-Path $Iverilog)) {
    throw "iverilog not found: $Iverilog"
}
if (!(Test-Path $Vvp)) {
    throw "vvp not found: $Vvp"
}

Push-Location $ProjectDir
try {
    New-Item -ItemType Directory -Force -Path ".\sim" | Out-Null
    New-Item -ItemType Directory -Force -Path ".\wave" | Out-Null

    & $Iverilog -g2012 -Wall -DSIM `
        -o ".\sim\gearbox_tb.vvp" `
        ".\sim\gearbox_tb.v" `
        ".\src\gw1nz_1_test_top.v" `
        ".\src\pll_20m_to_400m.v" `
        ".\generated\ides8_8ch\gowin_ides8_8ch.v" `
        ".\src\counter16_400_source.v" `

    $SimOutput = & $Vvp ".\sim\gearbox_tb.vvp" 2>&1
    $SimOutput | ForEach-Object { Write-Host $_ }
    if ($LASTEXITCODE -ne 0) {
        throw "vvp failed with exit code $LASTEXITCODE"
    }
    if (($SimOutput -join "`n") -notmatch "PASS gearbox_tb") {
        throw "simulation did not report PASS; refusing to create wave\\gearbox_tb.dsl"
    }

    python ".\tools\vcd_to_dsl.py" ".\sim\gearbox_tb.vcd" --output-dir ".\wave" --numchannels 128 --downsample 100 --force
}
finally {
    Pop-Location
}
