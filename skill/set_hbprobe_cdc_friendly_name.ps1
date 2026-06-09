param(
    [string]$Name = "HB Probe Basic CDC",
    [switch]$RestartDevice
)

$ErrorActionPreference = "Stop"

$isAdmin = ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).
    IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    throw "Administrator PowerShell is required because Device Manager display name is stored under HKLM:\SYSTEM\CurrentControlSet\Enum."
}

$port = Get-PnpDevice -Class Ports |
    Where-Object {
        $_.InstanceId -like "USB\VID_0D28&PID_0205&MI_00*" -and
        $_.Status -eq "OK"
    } |
    Select-Object -First 1

if (-not $port) {
    throw "HBProbe CDC COM port not found. Reconnect the device and try again."
}

if ($port.FriendlyName -match "\(COM[0-9]+\)") {
    $comSuffix = $Matches[0]
} else {
    $serial = Get-CimInstance Win32_SerialPort |
        Where-Object { $_.PNPDeviceID -eq $port.InstanceId } |
        Select-Object -First 1
    if ($serial -and $serial.DeviceID) {
        $comSuffix = "($($serial.DeviceID))"
    } else {
        throw "Could not determine COM port number for $($port.InstanceId)."
    }
}

$friendlyName = "$Name $comSuffix"
$regPath = "HKLM:\SYSTEM\CurrentControlSet\Enum\$($port.InstanceId)"
Set-ItemProperty -Path $regPath -Name FriendlyName -Value $friendlyName

Write-Host "Updated $($port.InstanceId)"
Write-Host "FriendlyName = $friendlyName"
if ($RestartDevice) {
    Disable-PnpDevice -InstanceId $port.InstanceId -Confirm:$false
    Enable-PnpDevice -InstanceId $port.InstanceId -Confirm:$false
} else {
    Write-Host "Disable/enable the device or replug USB if Device Manager is already open."
}
