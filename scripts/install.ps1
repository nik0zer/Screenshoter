#Requires -RunAsAdministrator
param([switch]$Client, [switch]$Supervisor, [switch]$ShareScreenshots)
$ErrorActionPreference = 'Stop'

function Set-ProjectionRule($Name, $Program, $Protocol, $Port) {
    $settings = @{
        Name = "Screenshoter.Projection.$Name"; DisplayName = "Screenshoter Projection $Name"
        Program = $Program; Protocol = $Protocol; LocalPort = $Port; RemoteAddress = 'LocalSubnet'
        Direction = 'Inbound'; Action = 'Allow'; Profile = 'Private'
    }
    if (Get-NetFirewallRule -Name $settings.Name -ErrorAction SilentlyContinue) {
        Remove-NetFirewallRule -Name $settings.Name
    }
    New-NetFirewallRule @settings | Out-Null
}
if ($Client) {
    # ISCC's text parser cannot represent VK_OEM_6 on all keyboard layouts.
    $desktop = [Environment]::GetFolderPath('CommonDesktopDirectory')
    $shortcutName = 'Screenshoter Client.lnk'
    $shell = New-Object -ComObject Shell.Application
    $shortcut = $shell.NameSpace($desktop).ParseName($shortcutName).GetLink
    $shortcut.Hotkey = 0x03DD  # Ctrl + Shift + VK_OEM_6 (right bracket)
    $shortcut.Save((Join-Path $desktop $shortcutName))

    $clientExe = Join-Path $PSScriptRoot 'bin\ScreenshoterClient.exe'
    Set-ProjectionRule 'Client.Control' $clientExe TCP 49372
    Set-ProjectionRule 'Client.Media' $clientExe UDP Any
}
if ($Supervisor) {
    Set-ProjectionRule 'Supervisor.Media' (Join-Path $PSScriptRoot 'bin\ScreenshoterSupervisor.exe') UDP Any
}
if ($Client -and $ShareScreenshots) {
    Set-ProjectionRule 'Client.PNG' 'System' TCP 445
    $share = Get-SmbShare -Name SS -ErrorAction SilentlyContinue
    if ($share -and $share.Path -ne 'C:\SS') { throw 'The share SS belongs to another directory.' }
    if (!$share) {
        $readers = ([Security.Principal.SecurityIdentifier]'S-1-5-11').Translate([Security.Principal.NTAccount]).Value
        New-SmbShare -Name SS -Path 'C:\SS' -ReadAccess $readers -Description 'Screenshoter Projection manual PNGs' | Out-Null
        New-Item -Path (Join-Path $PSScriptRoot 'owns-ss-share') -ItemType File -Force | Out-Null
    }
}
