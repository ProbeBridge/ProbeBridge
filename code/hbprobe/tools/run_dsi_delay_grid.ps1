[CmdletBinding()]
param(
    [int] $LaneMbps = 1200,
    [int] $PclkKHz = 120000,
    [int] $Width = 128,
    [int] $Height = 64,
    [double] $SoakSeconds = 0.1,
    [int[]] $Taps = @(0, 16, 32, 48, 64, 80, 96, 112, 127),
    [int[]] $Lane0Taps = @(),
    [int[]] $Lane1Taps = @(),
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
$lane0Values = if ($Lane0Taps.Count -gt 0) { $Lane0Taps } else { $Taps }
$lane1Values = if ($Lane1Taps.Count -gt 0) { $Lane1Taps } else { $Taps }

$rows = [System.Collections.Generic.List[object]]::new()
try {
    foreach ($lane0 in $lane0Values) {
        foreach ($lane1 in $lane1Values) {
            & python $toolPath sweep `
                --mode raw `
                --lane-mbps $LaneMbps `
                --pclk-khz $PclkKHz `
                --width $Width `
                --height $Height `
                --soak $SoakSeconds `
                --repeat 1 `
                --delay-lane0 $lane0 `
                --delay-lane1 $lane1 `
                --csv $pointPath 2>&1 | Out-Null

            if (Test-Path -LiteralPath $pointPath -PathType Leaf) {
                $row = Import-Csv -LiteralPath $pointPath | Select-Object -First 1
                if ($null -ne $row) {
                    $rows.Add($row)
                }
            }
        }

        $validCount = @(
            $rows | Where-Object { [int64] $_.packets -gt 0 }
        ).Count
        $passCount = @(
            $rows | Where-Object { $_.result -eq "PASS" }
        ).Count
        Write-Output (
            "lane0={0} complete: rows={1} valid={2} pass={3}" -f
            $lane0, $rows.Count, $validCount, $passCount
        )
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
            @{ Expression = { -[int64] $_.packets } } |
        Select-Object -First 12 `
            delay_lane0,
            delay_lane1,
            result,
            packets,
            good_user_bytes,
            sweep_group_errors_per_packet_median,
            effective_mbps
    $ranked | Format-Table -AutoSize
}
finally {
    & python $toolPath stop 2>&1 | Out-Null
    if (Test-Path -LiteralPath $pointPath -PathType Leaf) {
        Remove-Item -LiteralPath $pointPath -Force
    }
}
