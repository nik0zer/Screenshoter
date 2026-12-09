param([switch]$Preview, [switch]$Remove)
$ErrorActionPreference = 'Stop'
$name = 'Screenshoter.Projection.Client'
$directory = Join-Path $PSScriptRoot 'identity'
$manager = [Windows.Management.Deployment.PackageManager, Windows.Management.Deployment, ContentType=WindowsRuntime]::new()

function Test-Location($Sid, $Package) {
    $entry = $manager.FindPackageForUser($Sid, $Package.PackageFullName)
    return $entry -and ($entry.EffectiveExternalPath -eq $PSScriptRoot)
}

if ($Remove) {
    foreach ($marker in Get-ChildItem -LiteralPath $directory -Filter 'registered-S-*.txt' -File) {
        $sid = $marker.BaseName.Substring('registered-'.Length)
        $family = (Get-Content -LiteralPath $marker.FullName -Raw).Trim()
        $packages = Get-AppxPackage -User $sid -Name $name | Where-Object PackageFamilyName -eq $family
        foreach ($package in $packages) {
            if (Test-Location $sid $package) {
                Remove-AppxPackage -User $sid -Package $package.PackageFullName
            }
        }
        Remove-Item -LiteralPath $marker.FullName
    }
    return
}

$archive = Join-Path $directory 'ScreenshoterClient.Identity.msix'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::OpenRead($archive)
try {
    $reader = [IO.StreamReader]::new($zip.GetEntry('AppxManifest.xml').Open())
    try { $manifest = [xml]$reader.ReadToEnd() } finally { $reader.Dispose() }
} finally { $zip.Dispose() }
$identity = $manifest.Package.Identity
if ($identity.Name -ne $name) { throw 'Unexpected identity package.' }
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$marker = Join-Path $directory ("registered-" + $sid + '.txt')
function Find-ClientPackage {
    Get-AppxPackage -Name $name | Where-Object Publisher -eq $identity.Publisher
}
$existing = Find-ClientPackage
if ($existing) {
    if (!(Test-Location $sid $existing)) { throw 'This identity already belongs to another installation.' }
}
if (!$existing -or [version]$existing.Version -lt [version]$identity.Version) {
    if ($Preview) {
        # A loose manifest can be registered on a development PC. Windows enforces its developer policy.
        $loose = Join-Path $directory 'AppxManifest.xml'
        Add-AppxPackage -Register $loose -ExternalLocation $PSScriptRoot
    } else {
        Add-AppxPackage -Path $archive -ExternalLocation $PSScriptRoot
    }
}
$installed = Find-ClientPackage
if (!$installed -or !(Test-Location $sid $installed)) { throw 'Windows did not register the client at this location.' }
[IO.File]::WriteAllText($marker, $installed.PackageFamilyName)
