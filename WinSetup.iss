#ifndef MyAppVersion
#define MyAppVersion "local"
#endif
[Setup]
AppId=ScreenshoterProjection
AppName=Screenshoter Projection
AppVersion={#MyAppVersion}
AppPublisher=Screenshoter
DefaultDirName={autopf}\Screenshoter Projection
DefaultGroupName=Screenshoter Projection
PrivilegesRequired=admin
MinVersion=10.0.18362
OutputDir=build
OutputBaseFilename=screenshoter-windows-setup-{#MyAppVersion}
Compression=lzma2/fast
SolidCompression=yes
WizardStyle=modern
ArchitecturesInstallIn64BitMode=x64compatible

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"

[CustomMessages]
en.ClientRole=Client — share screen, microphone and playback
ru.ClientRole=Клиент — передача экрана, микрофона и системного звука
en.SupervisorRole=Supervisor — view a paired client
ru.SupervisorRole=Супервайзер — просмотр демонстрации
en.SharingConsent=While Screenshoter Client is running, your paired supervisor can start sharing your screen, microphone and system audio. Pairing requires a matching code on both PCs. Windows outlines the captured display unless you grant the separate borderless capture permission from the tray menu. You can stop sharing from the client tray menu or with Ctrl+Shift+Z.
ru.SharingConsent=Пока Screenshoter Client запущен, сопряжённый супервайзер может включить передачу экрана, микрофона и системного звука. При первом сопряжении сверьте код на обоих ПК. Для показа без рамки пользователь клиента отдельно даёт разрешение Windows из меню трея. Остановить показ можно из меню трея клиента или сочетанием Ctrl+Shift+Z.

#ifdef PreviewClientIdentity
en.RegisterIdentity=Register for borderless capture on this account (preview requires Windows Developer Mode)
ru.RegisterIdentity=Зарегистрировать запрос показа без рамки (тестовая сборка, нужен режим разработчика Windows)
#else
en.RegisterIdentity=Register this Windows account to request borderless capture
ru.RegisterIdentity=Разрешить клиенту запрашивать у Windows показ без рамки (для этой учётной записи)
#endif
en.IdentityFailed=Windows could not register Screenshoter Client for the capture permission. Sharing will use the Windows border.
ru.IdentityFailed=Windows не удалось зарегистрировать клиент для запроса разрешения. Демонстрация будет работать с рамкой.
en.DevIdentityFailed=Windows could not register the development identity. The preview needs Windows Developer Mode to request borderless capture. Normal capture is available.
ru.DevIdentityFailed=Windows не зарегистрировала тестовый пакет. Для запроса показа без рамки в этой сборке нужен режим разработчика Windows. Обычный показ с рамкой доступен.

[Types]
Name: "client"; Description: "Client"
Name: "supervisor"; Description: "Supervisor"
Name: "both"; Description: "Client + Supervisor"

[Components]
Name: "client"; Description: "{cm:ClientRole}"; Types: client both; Flags: fixed
Name: "supervisor"; Description: "{cm:SupervisorRole}"; Types: supervisor both; Flags: fixed

[Tasks]
#ifdef WithClientIdentity
Name: "identity"; Description: "{cm:RegisterIdentity}"; Components: client; MinVersion: 10.0.22000
#endif
Name: "share"; Description: "Share manual screenshots (C:\SS) on the private LAN"; Components: client

[Dirs]
Name: "C:\SS"; Components: client; Permissions: users-modify; Flags: uninsneveruninstall

[Files]
#ifdef WithClientIdentity
#ifdef PreviewClientIdentity
Source: "build-portable-x64\identity\AppxManifest.xml"; DestDir: "{app}\identity"; Components: client; Tasks: identity; Flags: ignoreversion
Source: "build-portable-x64\identity\Assets\*"; DestDir: "{app}\identity\Assets"; Components: client; Tasks: identity; Flags: ignoreversion
#endif
Source: "build\ScreenshoterClient.Identity.msix"; DestDir: "{app}\identity"; Components: client; Tasks: identity; Flags: ignoreversion
Source: "build-portable-x64\identity\Assets\*"; DestDir: "{app}\Assets"; Components: client; Tasks: identity; Flags: ignoreversion
Source: "scripts\client_identity.ps1"; DestDir: "{app}"; Components: client; Tasks: identity; Flags: ignoreversion
#endif
Source: "build-portable-x64\*"; Excludes: "\bin\ScreenshoterClient.exe,\bin\ScreenshoterSupervisor.exe,\identity\*"; DestDir: "{app}"; Check: IsWin64; Flags: recursesubdirs ignoreversion
Source: "build-portable-x86\*"; Excludes: "\bin\ScreenshoterClient.exe,\bin\ScreenshoterSupervisor.exe,\identity\*"; DestDir: "{app}"; Check: not IsWin64; Flags: recursesubdirs ignoreversion
Source: "build-portable-x64\bin\ScreenshoterClient.exe"; DestDir: "{app}\bin"; Components: client; Check: IsWin64; Flags: ignoreversion
Source: "build-portable-x86\bin\ScreenshoterClient.exe"; DestDir: "{app}\bin"; Components: client; Check: not IsWin64; Flags: ignoreversion
Source: "build-portable-x64\bin\ScreenshoterSupervisor.exe"; DestDir: "{app}\bin"; Components: supervisor; Check: IsWin64; Flags: ignoreversion
Source: "build-portable-x86\bin\ScreenshoterSupervisor.exe"; DestDir: "{app}\bin"; Components: supervisor; Check: not IsWin64; Flags: ignoreversion
Source: "scripts\install.ps1"; DestDir: "{app}"; Flags: ignoreversion
Source: "scripts\uninstall.ps1"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{commondesktop}\Screenshoter Client"; Filename: "{app}\bin\ScreenshoterClient.exe"; Components: client
Name: "{group}\Screenshoter Client"; Filename: "{app}\bin\ScreenshoterClient.exe"; Components: client
Name: "{commondesktop}\Screenshoter Supervisor"; Filename: "{app}\bin\ScreenshoterSupervisor.exe"; Components: supervisor
Name: "{group}\Screenshoter Supervisor"; Filename: "{app}\bin\ScreenshoterSupervisor.exe"; Components: supervisor

[UninstallRun]
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy RemoteSigned -File ""{app}\client_identity.ps1"" -Remove"; Check: FileExists(ExpandConstant('{app}\client_identity.ps1')); Flags: waituntilterminated runhidden; RunOnceId: "ProjectionIdentity"
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy RemoteSigned -File ""{app}\uninstall.ps1"""; Flags: waituntilterminated runhidden; RunOnceId: "ProjectionNetwork"

[Code]
function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := MemoDirInfo + NewLine + MemoComponentsInfo + NewLine + MemoTasksInfo;
  if WizardIsComponentSelected('client') then
    Result := Result + NewLine + NewLine + ExpandConstant('{cm:SharingConsent}');
end;

procedure CurStepChanged(Step: TSetupStep);
var Args: String; ResultCode: Integer;
begin
  if Step = ssPostInstall then begin
    Args := '-NoProfile -ExecutionPolicy RemoteSigned -File "' + ExpandConstant('{app}\install.ps1') + '"';
    if WizardIsComponentSelected('client') then Args := Args + ' -Client';
    if WizardIsComponentSelected('supervisor') then Args := Args + ' -Supervisor';
    if WizardIsTaskSelected('share') then Args := Args + ' -ShareScreenshots';
    if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'), Args, '', SW_HIDE, ewWaitUntilTerminated, ResultCode) or (ResultCode <> 0) then
      RaiseException('Could not configure the private LAN rules or screenshot share.');
#ifdef WithClientIdentity
    if WizardIsTaskSelected('identity') then begin
      Args := '-NoProfile -ExecutionPolicy RemoteSigned -File "' + ExpandConstant('{app}\client_identity.ps1') + '"';
#ifdef PreviewClientIdentity
      Args := Args + ' -Preview';
#endif
      if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'), Args, '', SW_HIDE, ewWaitUntilTerminated, ResultCode) or (ResultCode <> 0) then
#ifdef PreviewClientIdentity
        MsgBox(ExpandConstant('{cm:DevIdentityFailed}'), mbInformation, MB_OK);
#else
        MsgBox(ExpandConstant('{cm:IdentityFailed}'), mbInformation, MB_OK);
#endif
    end;
#endif
  end;
end;
