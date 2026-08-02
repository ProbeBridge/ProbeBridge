[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$ExePath,

    [string]$Device = "HBProbe",
    [ValidateSet("h264", "yuy2")]
    [string]$Subtype = "h264",
    [string]$Output = "hbprobe_stress.h264",
    [switch]$NoOutput,
    [ValidateRange(1, 1000000)]
    [int]$Loops = 100,
    [ValidateRange(1, 86400)]
    [int]$Seconds = 2,
    [ValidateRange(100, 3600000)]
    [int]$ProcessTimeoutMs = 15000,
    [ValidateRange(1, 3600000)]
    [int]$FirstFrameTimeoutMs = 5000,
    [ValidateRange(1, 3600000)]
    [int]$FlushTimeoutMs = 3000,
    [ValidateRange(0, 3600000)]
    [int]$CycleDelayMs = 250
)

$ErrorActionPreference = "Stop"

function ConvertTo-JsonString([string]$Value) {
    if ($null -eq $Value) { return "null" }
    return ($Value | ConvertTo-Json -Compress)
}

function ConvertTo-NativeArgument([string]$Value) {
    if ($Value -notmatch '[\s"]') { return $Value }
    return '"' + $Value.Replace('\', '\').Replace('"', '\"') + '"'
}

function Get-CycleOutput([string]$Path, [int]$Cycle) {
    $absolute = [IO.Path]::GetFullPath($Path)
    $directory = [IO.Path]::GetDirectoryName($absolute)
    $stem = [IO.Path]::GetFileNameWithoutExtension($absolute)
    $extension = [IO.Path]::GetExtension($absolute)
    return [IO.Path]::Combine($directory, ('{0}.process{1:D4}{2}' -f $stem, $Cycle, $extension))
}

$resolvedExe = (Resolve-Path -LiteralPath $ExePath).Path
$passed = 0
$failed = 0
$timedOut = 0
$runWatch = [Diagnostics.Stopwatch]::StartNew()

for ($cycle = 1; $cycle -le $Loops; ++$cycle) {
    $cycleOutput = Get-CycleOutput $Output $cycle
    $arguments = @(
        '--device', $Device,
        '--subtype', $Subtype,
        '--seconds', $Seconds.ToString([Globalization.CultureInfo]::InvariantCulture),
        '--loops', '1',
        '--first-frame-timeout-ms', $FirstFrameTimeoutMs.ToString([Globalization.CultureInfo]::InvariantCulture),
        '--capture-timeout-ms', (($Seconds * 1000) + 3000).ToString([Globalization.CultureInfo]::InvariantCulture),
        '--flush-timeout-ms', $FlushTimeoutMs.ToString([Globalization.CultureInfo]::InvariantCulture)
    )
    if ($NoOutput) {
        $arguments += '--no-output'
        $cycleOutput = ''
    } else {
        $arguments += @('--output', $cycleOutput)
    }

    $startInfo = New-Object Diagnostics.ProcessStartInfo
    $startInfo.FileName = $resolvedExe
    $startInfo.Arguments = (($arguments | ForEach-Object { ConvertTo-NativeArgument ([string]$_) }) -join ' ')
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true

    $process = New-Object Diagnostics.Process
    $process.StartInfo = $startInfo
    $cycleWatch = [Diagnostics.Stopwatch]::StartNew()
    $null = $process.Start()
    $stdoutTask = $process.StandardOutput.ReadToEndAsync()
    $stderrTask = $process.StandardError.ReadToEndAsync()
    $completed = $process.WaitForExit($ProcessTimeoutMs)

    if (-not $completed) {
        ++$failed
        ++$timedOut
        try { $process.Kill() } catch { }
        $process.WaitForExit()
    } elseif ($process.ExitCode -eq 0) {
        ++$passed
    } else {
        ++$failed
    }

    $cycleWatch.Stop()
    $stdout = $stdoutTask.Result
    $stderr = $stderrTask.Result
    if (-not [String]::IsNullOrEmpty($stdout)) {
        [Console]::Out.Write($stdout)
    }
    if (-not [String]::IsNullOrEmpty($stderr)) {
        [Console]::Error.Write($stderr)
    }

    $exitCode = if ($completed) { $process.ExitCode } else { -1 }
    [Console]::Out.WriteLine(
        ('{{"event":"process_cycle","cycle":{0},"status":"{1}","exit_code":{2},"timed_out":{3},"elapsed_ms":{4},"output":{5}}}' -f
            $cycle,
            $(if ($completed -and $exitCode -eq 0) { 'ok' } else { 'error' }),
            $exitCode,
            $(if ($completed) { 'false' } else { 'true' }),
            $cycleWatch.Elapsed.TotalMilliseconds.ToString('0.###', [Globalization.CultureInfo]::InvariantCulture),
            (ConvertTo-JsonString $cycleOutput)))

    $process.Dispose()
    if ($cycle -ne $Loops -and $CycleDelayMs -gt 0) {
        Start-Sleep -Milliseconds $CycleDelayMs
    }
}

$runWatch.Stop()
[Console]::Out.WriteLine(
    ('{{"event":"process_summary","loops":{0},"passed":{1},"failed":{2},"timed_out":{3},"elapsed_ms":{4}}}' -f
        $Loops,
        $passed,
        $failed,
        $timedOut,
        $runWatch.Elapsed.TotalMilliseconds.ToString('0.###', [Globalization.CultureInfo]::InvariantCulture)))

if ($failed -eq 0) { exit 0 }
exit 1
