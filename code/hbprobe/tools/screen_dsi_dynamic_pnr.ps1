[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $PnrSummaryCsv,
    [Parameter(Mandatory = $true)]
    [string] $OutputDirectory,
    [int] $LaneMbps = 1200,
    [int] $PclkKHz = 120000,
    [int] $Width = 128,
    [int] $Height = 64,
    [double] $SoakSeconds = 0.1,
    [int[]] $Taps = @(0, 16, 32, 48, 64, 80, 96, 112, 127),
    [string[]] $SkipVariants = @()
)

$ErrorActionPreference = "Stop"

$programTool = Join-Path $PSScriptRoot "hb_gowin_program.py"
$dsiTool = Join-Path $PSScriptRoot "hbprobe_dsi_tx.py"
$gridTool = Join-Path $PSScriptRoot "run_dsi_delay_grid.ps1"
$summaryPath = [System.IO.Path]::GetFullPath($PnrSummaryCsv)
$reportRoot = [System.IO.Path]::GetFullPath($OutputDirectory)
if (-not (Test-Path -LiteralPath $reportRoot -PathType Container)) {
    New-Item -ItemType Directory -Path $reportRoot | Out-Null
}

$candidates = Import-Csv -LiteralPath $summaryPath |
    Where-Object { $_.Status -eq "WORD_PASS" } |
    Group-Object SHA256 |
    ForEach-Object {
        $_.Group |
            Sort-Object @{ Expression = { [double] $_.WordFmaxMHz };
                           Descending = $true } |
            Select-Object -First 1
    } |
    Where-Object { $SkipVariants -notcontains $_.Variant } |
    Sort-Object @{ Expression = { [double] $_.WordFmaxMHz };
                   Descending = $true }

$screenRows = [System.Collections.Generic.List[object]]::new()
try {
    foreach ($candidate in $candidates) {
        $variant = $candidate.Variant
        $bitstream = Join-Path $candidate.Directory `
            "impl\pnr\fpga_p4_dsi_crc25_mipiio_1to16_lv9.fs"
        $gridCsv = Join-Path $reportRoot (
            "hardware_dynamic_pnr_{0}_{1}_grid_w{2}.csv" -f
            $variant, $LaneMbps, $Width
        )

        Write-Output (
            "screening {0}: Fmax={1} MHz SHA256={2}" -f
            $variant, $candidate.WordFmaxMHz, $candidate.SHA256
        )
        & python $dsiTool stop 2>&1 | Out-Null
        & python $programTool upload $bitstream `
            --target sram --no-progress 2>&1 | Out-Null
        $uploadExit = $LASTEXITCODE
        $programExit = -1
        $delayReady = $false
        $delayStatusText = ""

        if ($uploadExit -eq 0) {
            # Some valid GW1N-9C images currently trigger the programmer's
            # known USER_CODE parser mismatch. Suppress that stderr here and
            # use the live d5/25 SPI signature below as the success criterion.
            $savedErrorActionPreference = $ErrorActionPreference
            try {
                $ErrorActionPreference = "Continue"
                & python $programTool program-sram --no-progress 2>&1 |
                    Out-Null
                $programExit = $LASTEXITCODE
            }
            finally {
                $ErrorActionPreference = $savedErrorActionPreference
            }
            for ($attempt = 0; $attempt -lt 3 -and -not $delayReady; $attempt++) {
                $delayStatus = & python $dsiTool delay-status 2>&1
                $delayStatusText = ($delayStatus -join " ")
                $delayReady = (
                    $LASTEXITCODE -eq 0 -and
                    $delayStatusText -match "fpga=d5/25" -and
                    $delayStatusText -match "supported=1" -and
                    $delayStatusText -match "safe=1"
                )
                if (-not $delayReady) {
                    Start-Sleep -Milliseconds 100
                }
            }
        }

        $rows = @()
        if ($delayReady) {
            & $gridTool `
                -LaneMbps $LaneMbps `
                -PclkKHz $PclkKHz `
                -Width $Width `
                -Height $Height `
                -SoakSeconds $SoakSeconds `
                -Taps $Taps `
                -OutputCsv $gridCsv
            if (Test-Path -LiteralPath $gridCsv -PathType Leaf) {
                $rows = @(Import-Csv -LiteralPath $gridCsv)
            }
        } else {
            Write-Warning (
                "Skipping {0}: upload={1} program={2} delay-status={3}" -f
                $variant, $uploadExit, $programExit, $delayStatusText
            )
        }

        $validRows = @($rows | Where-Object { [int64] $_.packets -gt 0 })
        $passRows = @($rows | Where-Object { $_.result -eq "PASS" })
        $ranked = @(
            $validRows |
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
                    @{ Expression = { -[int64] $_.good_user_bytes } }
        )
        $best = $ranked | Select-Object -First 1

        $screenRows.Add([pscustomobject]@{
            Variant = $variant
            WordFmaxMHz = [double] $candidate.WordFmaxMHz
            SHA256 = $candidate.SHA256
            UploadExit = $uploadExit
            ProgramExit = $programExit
            DelayReady = [int] $delayReady
            GridRows = $rows.Count
            ValidRows = $validRows.Count
            PassRows = $passRows.Count
            BestLane0 = if ($null -eq $best) { "" } else { $best.delay_lane0 }
            BestLane1 = if ($null -eq $best) { "" } else { $best.delay_lane1 }
            BestResult = if ($null -eq $best) { "" } else { $best.result }
            BestPackets = if ($null -eq $best) { 0 } else { $best.packets }
            BestGoodUserBytes = if ($null -eq $best) {
                0
            } else {
                $best.good_user_bytes
            }
            BestErrorsPerPacketMedian = if ($null -eq $best) {
                ""
            } else {
                $best.sweep_group_errors_per_packet_median
            }
            GridCsv = $gridCsv
        })
    }
}
finally {
    & python $dsiTool stop 2>&1 | Out-Null
}

$hardwareSummary = Join-Path $reportRoot (
    "hardware_dynamic_pnr_summary_{0}_w{1}.csv" -f $LaneMbps, $Width
)
$sorted = $screenRows |
    Sort-Object `
        @{ Expression = { -[int] $_.PassRows } },
        @{
            Expression = {
                if ([string]::IsNullOrWhiteSpace(
                    $_.BestErrorsPerPacketMedian
                )) {
                    [double]::PositiveInfinity
                } else {
                    [double] $_.BestErrorsPerPacketMedian
                }
            }
        },
        @{ Expression = { -[int64] $_.BestGoodUserBytes } }
$sorted | Export-Csv -LiteralPath $hardwareSummary `
    -NoTypeInformation -Encoding utf8
$sorted | Format-Table -AutoSize `
    Variant,
    WordFmaxMHz,
    DelayReady,
    GridRows,
    ValidRows,
    PassRows,
    BestLane0,
    BestLane1,
    BestErrorsPerPacketMedian
Write-Output ("hardware summary: {0}" -f $hardwareSummary)
