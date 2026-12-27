; MangaLore — Windows x64 Desktop App Installer (Inno Setup 6)
; Builds a single self-contained setup .exe with all offline AI models,
; built-in libwebp, PDFium, eSpeak-NG, WebView2 bootstrapper, and offline UI.

#define MyAppName "MangaLore"
#define MyAppVersion "2.0.0"
#define MyAppPublisher "Abir Al Mahmud (MangaLore)"
#define MyAppURL "https://github.com/amahmud2310004-stack/MangaLore"
#define MyAppExeName "MangaLore.exe"

[Setup]
AppId={{8D62A1B4-4F1E-4A93-9C8B-7A3E5D2F1042}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}/issues
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
AllowNoIcons=yes
LicenseFile=..\..\LICENSE
OutputDir=..\..\dist
OutputBaseFilename=MangaLore-Setup-v{#MyAppVersion}
SetupIconFile=..\resources\app.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName} {#MyAppVersion}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
WizardStyle=modern
DisableProgramGroupPage=yes
CloseApplications=yes
RestartApplications=no
; Potato-PC friendly LZMA2 settings: small 16MB dictionary keeps RAM low during install on 4GB PCs
Compression=lzma2/normal
LZMADictionarySize=16384
SolidCompression=no
VersionInfoVersion={#MyAppVersion}.0
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription=MangaLore — Emotional Manga Voice Reader Installer
VersionInfoProductName={#MyAppName}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "..\..\dist\MangaLore\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Comment: "Emotional Manga Voice Reader"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon; Comment: "Emotional Manga Voice Reader"

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
