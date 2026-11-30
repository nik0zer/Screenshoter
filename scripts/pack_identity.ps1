param(
    [Parameter(Mandatory)][string]$Stage,
    [Parameter(Mandatory)][string]$OutputDir
)
$ErrorActionPreference = 'Stop'
$Stage = (Resolve-Path -LiteralPath $Stage).Path
$OutputDir = [IO.Directory]::CreateDirectory($OutputDir).FullName
$kits = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10
$sdk = Get-ChildItem (Join-Path $kits 'bin') -Directory | Where-Object {
    $_.Name -match '^\d+\.\d+\.\d+\.\d+$' -and (Test-Path (Join-Path $_.FullName 'x64\MakeAppx.exe'))
} | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (!$sdk) { throw 'Install the Windows SDK with MakeAppx.' }
$makeappx = Join-Path $sdk.FullName 'x64\MakeAppx.exe'
$inputDir = Join-Path $Stage 'identity'
$manifest = [xml](Get-Content -LiteralPath (Join-Path $inputDir 'AppxManifest.xml') -Raw)
$exe = $manifest.Package.Applications.Application.Executable
$check = Join-Path $OutputDir ([guid]::NewGuid().ToString() + '.msix')
$mapping = "$check.txt"
$embedded = "$check.manifest"
try {
    & (Join-Path $sdk.FullName 'x64\mt.exe') -nologo "-inputresource:$(Join-Path $Stage $exe);#1" "-out:$embedded"
    if ($LASTEXITCODE) { throw 'Client executable manifest is missing.' }
    $assembly = [xml](Get-Content -LiteralPath $embedded -Raw)
    $binding = $assembly.assembly.msix
    $identity = $manifest.Package.Identity
    if ($binding.publisher -cne $identity.Publisher -or $binding.packageName -cne $identity.Name -or
        $binding.applicationId -cne $manifest.Package.Applications.Application.Id) {
        throw 'The client executable and package must declare the same identity.'
    }
    $map = @('[Files]', ('"{0}" "{1}"' -f (Join-Path $Stage $exe), $exe))
    foreach ($item in Get-ChildItem -LiteralPath $inputDir -File -Recurse) {
        $relative = $item.FullName.Substring($inputDir.Length + 1)
        $map += ('"{0}" "{1}"' -f $item.FullName, $relative)
    }
    [IO.File]::WriteAllLines($mapping, [string[]]$map, [Text.Encoding]::UTF8)
    & $makeappx pack /o /f $mapping /p $check
    if ($LASTEXITCODE) { throw 'Manifest or external client validation failed.' }
    # Windows resolves the EXE from ExternalLocation. Only assets and identity ship in the package.
    & $makeappx pack /nv /o /d $inputDir /p (Join-Path $OutputDir 'ScreenshoterClient.Identity.msix')
    if ($LASTEXITCODE) { throw 'Identity packaging failed.' }
} finally {
    foreach ($file in $mapping, $check, $embedded) {
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file -Force }
    }
}
