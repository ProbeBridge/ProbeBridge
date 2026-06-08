param(
    [string]$NamePrefix = "HB Probe Basic CDC"
)

$ErrorActionPreference = "Stop"

$devices = Get-CimInstance Win32_PnPEntity |
    Where-Object {
        $_.PNPDeviceID -like "USB\\VID_0D28&PID_0205&MI_00*" -and
        $_.Name -match "\(COM[0-9]+\)"
    }

if (-not $devices) {
    throw "HB Probe Basic CDC COM device was not found."
}

foreach ($dev in $devices) {
    $port = [regex]::Match($dev.Name, "\(COM[0-9]+\)").Value
    $friendly = "$NamePrefix $port"
    $regPath = "HKLM:\SYSTEM\CurrentControlSet\Enum\$($dev.PNPDeviceID)"

    Set-ItemProperty -Path $regPath -Name FriendlyName -Value $friendly
    Write-Host "$($dev.PNPDeviceID) -> $friendly"
}

Write-Host "Re-open Device Manager, or disable/enable the device, to refresh the displayed name."
