#ifndef MyAppVersion
  #define MyAppVersion "1.1.1"
#endif

; Inno 的 VersionInfoVersion 仅支持最多 4 段纯数字 (a.b.c.d)
#ifndef MyAppVersionInfo
  #define MyAppVersionInfo "1.1.1.0"
#endif

#define MyAppName "GlazeDock"
#define MyAppPublisher "elaysia-feng"
#define MyAppExeName "GlazeDock.exe"

[Setup]
AppId={{C94E7B2A-61D4-4E83-B8A5-3F19C2D84E10}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\GlazeDock
DefaultGroupName=GlazeDock
DisableProgramGroupPage=yes
DisableDirPage=no
OutputDir=..\dist
OutputBaseFilename=GlazeDockSetup
SetupIconFile=..\assets\glazedock.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
CloseApplications=yes
RestartApplications=no
AppMutex=Local\GlazeDockSingleInstanceMutex_v1
VersionInfoVersion={#MyAppVersionInfo}
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVersion}
VersionInfoDescription=GlazeDock Windows Installer

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加选项："; Flags: unchecked
Name: "autostart"; Description: "开机自动启动 GlazeDock"; GroupDescription: "附加选项："

[Files]
Source: "..\package\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\GlazeDock"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"
Name: "{autodesktop}\GlazeDock"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; Tasks: desktopicon
Name: "{userstartup}\GlazeDock"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; Tasks: autostart

[Run]
Filename: "{app}\{#MyAppExeName}"; Parameters: "--replace"; Description: "启动 GlazeDock"; Flags: nowait postinstall skipifsilent
