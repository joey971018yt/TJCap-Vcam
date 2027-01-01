[Setup]
AppId={{8E74A2B1-5C19-4D83-9A41-2F6C8D90E199}
AppName=TJCap
AppVersion=3.2.1
AppVerName=TJCap v3.2.1
AppPublisher=TJCap Project
AppPublisherURL=https://github.com/joey971018yt/TJCap-Vcam
DefaultDirName={autopf}\TJCap
DefaultGroupName=TJCap
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
SetupIconFile=..\assets\app_icon.ico
UninstallDisplayIcon={app}\TJCap.exe
UninstallDisplayName=TJCap
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
OutputDir=..\build-installer
OutputBaseFilename=TJCap-Setup-v3.2.1
CloseApplications=yes

[Tasks]
Name: "desktopicon"; Description: "在桌面建立「TJCap」App 捷徑 / Create Desktop Shortcut (&D)"; GroupDescription: "附加捷徑 / Additional Icons:"

[InstallDelete]
Type: files; Name: "{app}\JCast for iOS.exe"
Type: files; Name: "{app}\TJCap for iOS.exe"
Type: files; Name: "{app}\TJCap for Android.exe"
Type: files; Name: "{autodesktop}\JCast for iOS.lnk"
Type: files; Name: "{userdesktop}\JCast for iOS.lnk"
Type: files; Name: "{autodesktop}\TJCap for iOS.lnk"
Type: files; Name: "{userdesktop}\TJCap for iOS.lnk"
Type: files; Name: "{autodesktop}\TJCap for Android.lnk"
Type: files; Name: "{userdesktop}\TJCap for Android.lnk"
Type: filesandordirs; Name: "{autoprograms}\JCast for iOS"
Type: filesandordirs; Name: "{userprograms}\JCast for iOS"
Type: filesandordirs; Name: "{autoprograms}\TJCap for iOS"
Type: filesandordirs; Name: "{userprograms}\TJCap for iOS"
Type: filesandordirs; Name: "{autoprograms}\TJCap for Android"
Type: filesandordirs; Name: "{userprograms}\TJCap for Android"
Type: files; Name: "{app}\companion\TJCap-Companion-v1.0.0.apk"
Type: files; Name: "{app}\companion\TJCap-Companion-test.apk"

[Files]
Source: "..\release-msvc-win64\TJCap.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\ios_vcam_gui.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\ios_vcam_host.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\ios_vcam_driver_setup.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\ios_vcam_dshow.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\libusb-1.0.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\CHANGELOG.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\NOTICE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\release-msvc-win64\drivers\*"; DestDir: "{app}\drivers"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\release-msvc-win64\runtime\*"; DestDir: "{app}\runtime"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\release-msvc-win64\companion\*"; DestDir: "{app}\companion"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\TJCap"; Filename: "{app}\TJCap.exe"; IconFilename: "{app}\TJCap.exe"; Comment: "開啟 TJCap (iOS & Android)"
Name: "{group}\解除安裝 TJCap"; Filename: "{uninstallexe}"
Name: "{autodesktop}\TJCap"; Filename: "{app}\TJCap.exe"; IconFilename: "{app}\TJCap.exe"; Tasks: desktopicon; Comment: "開啟 TJCap (iOS & Android)"

[Run]
Filename: "{app}\ios_vcam_driver_setup.exe"; Parameters: "--install"; StatusMsg: "正在註冊 DirectShow 虛擬擷取卡、驅動與 ADB 服務..."; Flags: runhidden waituntilterminated
Filename: "{app}\TJCap.exe"; Description: "啟動 TJCap"; Flags: nowait postinstall skipifsilent shellexec

[UninstallRun]
Filename: "taskkill.exe"; Parameters: "/F /IM TJCap.exe /IM ""TJCap for iOS.exe"" /IM ""TJCap for Android.exe"" /IM ""JCast for iOS.exe"" /IM ios_vcam_gui.exe /IM ios_vcam_host.exe /IM adb.exe"; Flags: runhidden; RunOnceId: "StopRunningProcesses"
Filename: "{app}\ios_vcam_driver_setup.exe"; Parameters: "--uninstall"; Flags: runhidden waituntilterminated; RunOnceId: "UnregisterDriversAndDshow"
