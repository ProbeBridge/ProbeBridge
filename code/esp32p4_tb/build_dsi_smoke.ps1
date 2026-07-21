param(
    [string]$Port = "COM5",
    [int]$FlashBaud = 2000000,
    [string]$IdfPath = "D:\hbpn\esp-idf",
    [ValidateRange(1, 16)]
    [int]$Jobs = 3,
    [switch]$AllowUnvalidatedIdf,
    [switch]$Flash
)

$ErrorActionPreference = "Stop"
$projectDir = $PSScriptRoot
$buildDir = Join-Path $projectDir "build-dsi"
$sdkconfigPath = Join-Path $buildDir "sdkconfig"
$idfExport = Join-Path $IdfPath "export.bat"
$validatedIdfCommit = "fa8039b5cadb6e85dd830ff8c2c4bd73b6538aee"
$env:CMAKE_BUILD_PARALLEL_LEVEL = $Jobs.ToString()

if (-not (Test-Path -LiteralPath $idfExport)) {
    throw "ESP-IDF export script not found: $idfExport"
}

$idfCommit = & git -C $IdfPath rev-parse HEAD 2>$null
if (($LASTEXITCODE -ne 0) -or [string]::IsNullOrWhiteSpace($idfCommit)) {
    throw "Unable to identify ESP-IDF commit in $IdfPath"
}
$idfCommit = $idfCommit.Trim()
if (($idfCommit -ne $validatedIdfCommit) -and (-not $AllowUnvalidatedIdf)) {
    throw "ESP-IDF $idfCommit is not the validated $validatedIdfCommit; use -AllowUnvalidatedIdf only after review"
}

$actions = "reconfigure build"
$serialArgs = ""
if ($Flash) {
    $actions = "reconfigure build flash"
    $serialArgs = "-p $Port -b $FlashBaud"
}

$commandTemplate = ('call "{0}" >nul && idf.py -C "{1}" -B "{2}" ' +
                    '-D SDKCONFIG="{3}" -D P4_TB_ENABLE_DSI_TX_SMOKE=ON {4} {5}')
$command = $commandTemplate -f $idfExport, $projectDir, $buildDir,
                                $sdkconfigPath, $serialArgs, $actions

& cmd.exe /d /c $command
if ($LASTEXITCODE -ne 0) {
    throw "DSI smoke build/flash failed with exit code $LASTEXITCODE"
}

if ($Flash) {
    Write-Host "Flashed DSI smoke firmware on $Port. It boots with DSI disabled."
    Write-Host "After loading the FPGA input/high-Z image, open COM5 at 115200 and type: start"
} else {
    Write-Host "Built DSI smoke firmware in $buildDir (not flashed)."
}
