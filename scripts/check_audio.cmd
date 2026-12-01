@echo off
setlocal
set "clientDir=%~1"
if not defined clientDir if exist "%~dp0bin\ScreenshoterClient.exe" set "clientDir=%~dp0"
if not defined clientDir for /f "tokens=2,*" %%a in ('reg query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ScreenshoterProjection_is1" /v InstallLocation 2^>nul') do set "clientDir=%%b"
if not defined clientDir set "clientDir=%ProgramFiles%\Screenshoter Projection"
if not exist "%clientDir%\bin\libgstreamer-1.0-0.dll" (
    echo Screenshoter runtime not found. Drag its installation folder onto this file.
    pause
    exit /b 1
)
set "arch="
for /f %%a in ('powershell -NoProfile -Command "$f=[IO.BinaryReader]::new([IO.File]::OpenRead([IO.Path]::Combine($env:clientDir,'bin','libgstreamer-1.0-0.dll'))); try { $f.BaseStream.Position=60; $offset=$f.ReadInt32(); $f.BaseStream.Position=$offset+4; switch ($f.ReadUInt16()) { 332 { 'x86' } 34404 { 'x64' } } } finally { $f.Close() }"') do set "arch=%%a"
if not defined arch (
    echo Could not identify the audio runtime architecture.
    pause
    exit /b 1
)
set "PATH=%clientDir%\bin;%PATH%"
set "GST_PLUGIN_SYSTEM_PATH_1_0=%clientDir%\lib\gstreamer-1.0"
set "GST_PLUGIN_SCANNER_1_0=%clientDir%\libexec\gstreamer-1.0\gst-plugin-scanner.exe"
"%~dp0%arch%\projection_audio_check.exe"
set "status=%errorlevel%"
pause
exit /b %status%
