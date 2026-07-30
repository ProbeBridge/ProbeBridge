[CmdletBinding()]
param(
    [int] $LaneMbps = 1200,
    [int] $PclkKHz = 120000,
    [int] $Width = 128,
    [int] $Height = 64,
    [double] $SoakSeconds = 0.1,
    [int] $Lane0Tap = 32,
    [int] $Lane1Tap = 0,
    [int[]] $Codes = (0..63),
    [Parameter(Mandatory = $true)]
    [string] $OutputCsv
)

$ErrorActionPreference = "Stop"

$toolPath = Join-Path $PSScriptRoot "hbprobe_dsi_tx.py"
$outputPath = [System.IO.Path]::GetFullPath($OutputCsv)
$outputDirectory = Split-Path -Parent $outputPath
if (-not (Test-Path -LiteralPath $outputDirectory -PathType Container)) {
    New-Item -ItemType Directory -Path $outputDirectory | Out-Null
}
$pointPath = Join-Path $outputDirectory (
    ".{0}.point.csv" -f [System.IO.Path]::GetFileNameWithoutExtension($outputPath)
)

$rows = [System.Collections.Generic.List[object]]::new()
try {
    foreach ($code in $Codes) {
        if ($code -lt 0 -or $code -gt 0x3f) {
            throw "HSFREQRANGE code must be 0..0x3f: $code"
        }
        $codeText = "0x{0:x2}" -f $code
        & python $toolPath phy-hsfreq $codeText 2>&1 | Out-Null
        & python $toolPath sweep `
            --mode raw `
            --lane-mbps $LaneMbps `
            --pclk-khz $PclkKHz `
            --width $Width `
            --height $Height `
            --soak $SoakSeconds `
            --repeat 1 `
            --delay-lane0 $Lane0Tap `
            --delay-lane1 $Lane1Tap `
            --csv $pointPath 2>&1 | Out-Null

        if (Test-Path -LiteralPath $pointPath -PathType Leaf) {
            $row = Import-Csv -LiteralPath $pointPath | Select-Object -First 1
            if ($null -ne $row) {
                $row | Add-Member -NotePropertyName phy_hsfreq `
                    -NotePropertyValue $code
                $rows.Add($row)
            }
        }
        if (($code % 8) -eq 7) {
            $validCount = @(
                $rows | Where-Object { [int64] $_.packets -gt 0 }
            ).Count
            $passCount = @(
                $rows | Where-Object { $_.result -eq "PASS" }
            ).Count
            Write-Output (
                "through 0x{0:x2}: rows={1} valid={2} pass={3}" -f
                $code, $rows.Count, $validCount, $passCount
            )
        }
    }

    $rows | Export-Csv -LiteralPath $outputPath -NoTypeInformation -Encoding utf8
    Write-Output ("wrote {0} rows to {1}" -f $rows.Count, $outputPath)

    $ranked = $rows |
        Where-Object { [int64] $_.packets -gt 0 } |
        Sort-Object `
            @{
                Expression = {
                    if ([string]::IsNullOrWhiteSpace(
                        $_.sweep_group_errors_per_packet_median
                    )) {
                        [double]::PositiveInfinity
                    } else {
                        [double] $_.sweep_group_errors_per_packet_median
                    }
                }
            },
            @{ Expression = { -[int64] $_.good_user_bytes } } |
        Select-Object -First 16 `
            phy_hsfreq,
            result,
            packets,
            good_user_bytes,
            sweep_group_errors_per_packet_median,
            effective_mbps
    $ranked | Format-Table -AutoSize
}
finally {
    & python $toolPath phy-hsfreq none 2>&1 | Out-Null
    & python $toolPath stop 2>&1 | Out-Null
    if (Test-Path -LiteralPath $pointPath -PathType Leaf) {
        Remove-Item -LiteralPath $pointPath -Force
    }
}
