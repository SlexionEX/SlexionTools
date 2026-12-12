; ============================================================================
;  SlexionTools 单文件离线安装包（Self-Extracting Wrapper）
; ============================================================================
;  为什么需要这一层：
;      dist\setup\ 里的 SlexionToolsSetup.exe 已经把「要安装的程序本体 + 全套 Qt
;      运行时」压进了自己的 SXPKG 归档（单文件自解包），但**安装器自己也是 Qt
;      动态程序** —— 缺了同目录的 Qt6Core/Gui/Widgets.dll 与 platforms\
;      qwindows.dll 就会以 0xC0000135 退出。
;      Qt 是动态库，没法塞进 exe，所以 dist\setup 的交付形态天然是「exe + 侧车
;      DLL 目录」。本脚本用一个**不依赖 Qt** 的 Inno 外壳把这个目录整体压成
;      单个 exe：运行时先解包到临时目录 → 启动原安装器 → 安装器退出后清理。
;
;  产物：
;      dist\SlexionTools_0.3.0_x64_Setup.exe
;
;  编译：
;      "D:\Programs\Inno Setup 7\ISCC.exe" wrapper.iss
;
;  参数透传：
;      外壳收到的命令行参数原样转给内层安装器，因此
;      SlexionTools_0.3.0_x64_Setup.exe --silent --dir D:\x 一样可用于自动化。
; ============================================================================

#define SrcDir   "D:\Project\SlexionTools\dist\setup"
#define OutDir   "D:\Project\SlexionTools\dist"
#define AppVer   "0.3.0"

[Setup]
AppId={{8E2A5C41-6F3B-4D7A-9C18-2B5E7A94D013}
AppName=Slexion Tools
AppVersion={#AppVer}
AppVerName=Slexion Tools {#AppVer}
AppPublisher=Slexion
VersionInfoVersion={#AppVer}.0
VersionInfoProductName=Slexion Tools
VersionInfoDescription=Slexion Tools Offline Installer
VersionInfoCompany=Slexion
DefaultDirName={tmp}\sxsetup
Uninstallable=no
OutputDir={#OutDir}
OutputBaseFilename=SlexionTools_{#AppVer}_x64_Setup
SetupIconFile=D:\Project\SlexionTools\installer\resources\slexion.ico
Compression=lzma2/max
SolidCompression=yes
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
DisableFinishedPage=yes
DisableWelcomePage=yes
DisableStartupPrompt=yes
PrivilegesRequired=lowest
ChangesAssociations=no
ChangesEnvironment=no
AllowNoIcons=yes
MinVersion=10.0

[Files]
; deleteafterinstall：内层安装器跑完后自动清掉临时解包目录
Source: "{#SrcDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs deleteafterinstall

[Run]
Filename: "{app}\SlexionToolsSetup.exe"; Parameters: "{code:GetInnerArgs}"; WorkingDir: "{app}"; \
    Flags: waituntilterminated

[Code]
{ 把外壳收到的参数转给内层安装器。
  必须丢掉所有 "/" 开头的参数 —— 那是 Inno 自己的开关（/SILENT、/LOG 等）；
  内层用 QCommandLineParser::process()，遇到未知选项会直接 exit(1)。 }
function GetInnerArgs(Param: String): String;
var
  I: Integer;
  S, A: String;
begin
  S := '';
  for I := 1 to ParamCount do
  begin
    A := ParamStr(I);
    if Copy(A, 1, 1) <> '/' then
    begin
      if Pos(' ', A) > 0 then
        A := '"' + A + '"';
      S := S + ' ' + A;
    end;
  end;
  Result := Trim(S);
end;

{ 解包期间只留一个进度页，并说明这一步在做什么，避免用户以为没反应 }
procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpInstalling then
  begin
    WizardForm.StatusLabel.Caption := 'Preparing the installer, please wait...';
    WizardForm.ProgressGauge.Style := npbstMarquee;
  end;
end;
