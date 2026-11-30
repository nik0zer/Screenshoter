#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
foreach ($suffix in 'Client.PNG', 'Client.Control', 'Client.Media', 'Supervisor.Media') {
    Get-NetFirewallRule -Name "Screenshoter.Projection.$suffix" -ErrorAction SilentlyContinue | Remove-NetFirewallRule
}
$marker = Join-Path $PSScriptRoot 'owns-ss-share'
if (Test-Path -LiteralPath $marker) {
    $share = Get-SmbShare -Name SS -ErrorAction SilentlyContinue
    if ($share -and $share.Path -eq 'C:\SS' -and $share.Description -eq 'Screenshoter Projection manual PNGs') {
        Remove-SmbShare -Name SS -Force
    }
    Remove-Item -LiteralPath $marker
}
