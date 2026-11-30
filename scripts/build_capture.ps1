param(
    [Parameter(Mandatory)][ValidateSet('x64', 'x86')][string]$Architecture,
    [Parameter(Mandatory)][string]$OutputDir
)
$ErrorActionPreference = 'Stop'
$locator = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $locator -latest -products '*' -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Install Visual Studio 2022 C++ Build Tools and a Windows 10 or 11 SDK.' }
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (!(Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake.exe).Source }
$platform = if ($Architecture -eq 'x86') { 'Win32' } else { 'x64' }
$dest = [IO.Directory]::CreateDirectory($OutputDir).FullName
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$scratch = [IO.Directory]::CreateDirectory((Join-Path $tempRoot ('ScreenshoterCapture-' + [guid]::NewGuid()))).FullName
try {
    # MSBuild requires a local drive for its intermediate files when invoked from WSL.
    $source = Join-Path $scratch 'src'
    $build = Join-Path $scratch 'build'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\src\capture') -Destination $source -Recurse
    & $cmake -S $source -B $build -G 'Visual Studio 17 2022' -A $platform
    if ($LASTEXITCODE) { throw 'Capture module configuration failed' }
    & $cmake --build $build --config Release
    if ($LASTEXITCODE) { throw 'Capture module build failed' }
    Copy-Item -LiteralPath (Join-Path $build 'Release\ScreenshoterCapture.dll') -Destination $dest -Force
} finally {
    if ((Split-Path $scratch -Parent).TrimEnd('\') -eq $tempRoot.TrimEnd('\') -and
        (Split-Path $scratch -Leaf) -match '^ScreenshoterCapture-[0-9a-f-]{36}$') {
        Remove-Item -LiteralPath $scratch -Recurse -Force
    }
}
