; SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
; SPDX-License-Identifier: AGPL-3.0-or-later
;
; Umbriel Bass Windows installer (Inno Setup 6). Built by tools/package.ps1, which stages the files and passes:
;   /DAppVersion=<CMake project VERSION>   /DStageDir=<staged files>   /O<output folder>
; Unsigned until code signing is set up (RELEASING.md). Installs per machine (administrator): the VST3 and the CLAP
; into Common Files, the standalone app into Program Files. Uninstalling removes only what this installer put there;
; user data in %APPDATA%\Umbriel Audio\Umbriel Bass (rigs, bass profiles, UI settings, autosaves, the model store) is
; never touched, by install, upgrade or uninstall. On a processor without AVX2 setup explains and stops ([Code]).

#ifndef AppVersion
  #error Pass /DAppVersion=<version> (tools/package.ps1 does)
#endif
#ifndef StageDir
  #error Pass /DStageDir=<folder with the staged files> (tools/package.ps1 does)
#endif

#define AppName "Umbriel Bass"
#define AppPublisher "Umbriel Audio"
#define AppRepo "https://github.com/umbriel-audio/umbriel-bass"

[Setup]
; The AppId identifies the product to Windows and to upgrades. It NEVER changes (RELEASING.md): a new id would install
; a second copy beside the old one instead of upgrading it in place.
AppId={{2CE5839C-40A0-42A1-84E6-86A75EE72B50}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppRepo}
AppSupportURL={#AppRepo}/issues
AppUpdatesURL={#AppRepo}/releases
AppCopyright=Copyright (C) 2026 Peter Kruger and the Umbriel Bass contributors
VersionInfoVersion={#AppVersion}
VersionInfoProductName={#AppName}
VersionInfoCompany={#AppPublisher}
VersionInfoDescription={#AppName} {#AppVersion} Setup
DefaultDirName={commonpf64}\{#AppPublisher}\{#AppName}
DisableProgramGroupPage=yes
LicenseFile={#StageDir}\LICENSE
OutputBaseFilename=UmbrielBass-{#AppVersion}-windows-x64-setup
; Lists every file compiled into the setup; tools/package.ps1 -Verify checks it.
OutputManifestFile=UmbrielBass-{#AppVersion}-windows-x64-setup-manifest.txt
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
MinVersion=10.0
UninstallDisplayName={#AppName}
UninstallDisplayIcon={uninstallexe}
; Upgrades: the same AppId reuses the previous folder and component choices; a running standalone (or a DAW holding
; the plugin) is closed through the Restart Manager after asking.
UsePreviousAppDir=yes
UsePreviousSetupType=yes
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Types]
Name: "full"; Description: "Full installation (VST3, CLAP and standalone)"
Name: "custom"; Description: "Custom installation"; Flags: iscustom

[Components]
Name: "vst3"; Description: "VST3 plugin (Common Files\VST3)"; Types: full custom
Name: "clap"; Description: "CLAP plugin (Common Files\CLAP)"; Types: full custom
Name: "standalone"; Description: "Standalone practice app (with a Start menu shortcut)"; Types: full custom

[Dirs]
; Shared plugin folders other plugins use too: created if missing, never removed.
Name: "{commoncf64}\VST3"; Components: vst3; Flags: uninsneveruninstall
Name: "{commoncf64}\CLAP"; Components: clap; Flags: uninsneveruninstall

[InstallDelete]
; An upgrade replaces the whole VST3 bundle, so no file from an older version's bundle lingers inside it.
Type: filesandordirs; Name: "{commoncf64}\VST3\Umbriel Bass.vst3"; Components: vst3

[Files]
Source: "{#StageDir}\Umbriel Bass.vst3\*"; DestDir: "{commoncf64}\VST3\Umbriel Bass.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#StageDir}\Umbriel Bass.clap"; DestDir: "{commoncf64}\CLAP"; Components: clap; Flags: ignoreversion
Source: "{#StageDir}\Umbriel Bass.exe"; DestDir: "{app}"; Components: standalone; Flags: ignoreversion
Source: "{#StageDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\INSTALL.txt"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\Umbriel Bass.exe"; Components: standalone

[Run]
; As the signed-in user, not elevated, so the app's settings land in that user's %APPDATA%.
Filename: "{app}\Umbriel Bass.exe"; Description: "Start {#AppName}"; Components: standalone; Flags: nowait postinstall skipifsilent unchecked runasoriginaluser

; No [UninstallDelete] section on purpose: the uninstaller removes only the files above, never user data.

[Code]
{ AVX2 check (docs/features/formats-and-platform.md). Umbriel Bass is built for AVX2 (CMakeLists.txt: /arch:AVX2), so
  on a processor without it neither the plugin nor the app can run: setup says so and stops before installing
  anything. Windows reports AVX2 through IsProcessorFeaturePresent(40), but builds that predate that feature number
  report FALSE for it on any processor. So a FALSE counts only when the same Windows reports one of its neighbours
  (SSSE3, SSE4.1, SSE4.2, AVX: every processor with AVX2 has them all); when it reports none of them, setup can't
  tell, warns and asks (a silent install goes ahead). }
const
  PF_SSSE3_INSTRUCTIONS_AVAILABLE = 36;
  PF_SSE4_1_INSTRUCTIONS_AVAILABLE = 37;
  PF_SSE4_2_INSTRUCTIONS_AVAILABLE = 38;
  PF_AVX_INSTRUCTIONS_AVAILABLE = 39;
  PF_AVX2_INSTRUCTIONS_AVAILABLE = 40;

function IsProcessorFeaturePresent(ProcessorFeature: Cardinal): Integer;
  external 'IsProcessorFeaturePresent@kernel32.dll stdcall';

function HasFeature(ProcessorFeature: Cardinal): Boolean;
begin
  Result := IsProcessorFeaturePresent(ProcessorFeature) <> 0;
end;

function InitializeSetup(): Boolean;
var
  WindowsReportsNewerFeatures: Boolean;
begin
  Result := True;
  if HasFeature(PF_AVX2_INSTRUCTIONS_AVAILABLE) then
    Exit;
  WindowsReportsNewerFeatures := HasFeature(PF_SSSE3_INSTRUCTIONS_AVAILABLE) or HasFeature(PF_SSE4_1_INSTRUCTIONS_AVAILABLE)
    or HasFeature(PF_SSE4_2_INSTRUCTIONS_AVAILABLE) or HasFeature(PF_AVX_INSTRUCTIONS_AVAILABLE);
  if WindowsReportsNewerFeatures then
  begin
    SuppressibleMsgBox('{#AppName} needs a processor with AVX2 (Intel Haswell or AMD Excavator, 2013-2015, and newer). '
      + 'This computer''s processor doesn''t have AVX2, so the plugin and the standalone app can''t run on it.'
      + #13#10#13#10 + 'Setup will now close without installing anything.', mbCriticalError, MB_OK, IDOK);
    Result := False;
  end
  else
    Result := SuppressibleMsgBox('Setup can''t tell whether this computer''s processor has AVX2: this version of '
      + 'Windows doesn''t report it. {#AppName} needs AVX2 (Intel Haswell or AMD Excavator, 2013-2015, and newer); '
      + 'without it the plugin and the standalone app won''t load.' + #13#10#13#10 + 'Install anyway?',
      mbConfirmation, MB_YESNO, IDYES) = IDYES;
end;
