Unicode true
!include "MUI2.nsh"
!include "x64.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"
Name "FlowDesk"
OutFile "FlowDesk-Setup-x64.exe"
InstallDir "$LOCALAPPDATA\Programs\FlowDesk"
RequestExecutionLevel user
SetCompressor /SOLID lzma
SetCompressorDictSize 32
BrandingText "FlowDesk  •  Windows x64"
!define APPKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\FlowDesk"
!define MUI_ICON "flow.ico"
!define MUI_UNICON "flow.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "欢迎安装 FlowDesk"
!define MUI_WELCOMEPAGE_TEXT "在同一个窗口中浏览多个文件夹，预览图片、文档和视频。$\r$\n$\r$\n安装程序将为当前用户安装 FlowDesk，已包含 .NET 运行时。$\r$\n$\r$\n安装位置$\r$\n$INSTDIR"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\FlowDesk.exe"
!define MUI_FINISHPAGE_RUN_TEXT "启动 FlowDesk"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH
!insertmacro MUI_LANGUAGE "SimpChinese"
VIProductVersion "1.1.0.0"
VIAddVersionKey "FileDescription" "FlowDesk 安装程序"
VIAddVersionKey "ProductName" "FlowDesk"
VIAddVersionKey "FileVersion" "1.1.0"
VIAddVersionKey "LegalCopyright" "FlowDesk"
Var CheckMode
Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "FlowDesk 需要 64 位 Windows。"
    Abort
  ${EndIf}
  ${GetParameters} $0
  ClearErrors
  ${GetOptions} $0 "/CHECK" $1
  ${IfNot} ${Errors}
    StrCpy $CheckMode 1
  ${EndIf}
FunctionEnd
Section "FlowDesk 主程序" App
  SectionIn RO
  SetShellVarContext current
  SetOutPath "$INSTDIR"
  File /r "payload\*"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  ${If} $CheckMode != 1
    CreateShortcut "$SMPROGRAMS\FlowDesk.lnk" "$INSTDIR\FlowDesk.exe"
    WriteRegStr HKCU "${APPKEY}" "DisplayName" "FlowDesk"
    WriteRegStr HKCU "${APPKEY}" "DisplayIcon" "$INSTDIR\FlowDesk.exe"
    WriteRegStr HKCU "${APPKEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${APPKEY}" "DisplayVersion" "1.1.0"
    WriteRegStr HKCU "${APPKEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegDWORD HKCU "${APPKEY}" "NoModify" 1
    WriteRegDWORD HKCU "${APPKEY}" "NoRepair" 1
    ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
    WriteRegDWORD HKCU "${APPKEY}" "EstimatedSize" $0
  ${EndIf}
SectionEnd
Section "桌面快捷方式" DesktopLink
  ${If} $CheckMode != 1
    CreateShortcut "$DESKTOP\FlowDesk.lnk" "$INSTDIR\FlowDesk.exe"
  ${EndIf}
SectionEnd
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
!insertmacro MUI_DESCRIPTION_TEXT ${App} "安装文件管理器、预览组件及运行时，并添加开始菜单快捷方式。"
!insertmacro MUI_DESCRIPTION_TEXT ${DesktopLink} "在当前用户桌面创建 FlowDesk 快捷方式。"
!insertmacro MUI_FUNCTION_DESCRIPTION_END
Section "Uninstall"
  SetShellVarContext current
  ReadRegStr $0 HKCU "${APPKEY}" "InstallLocation"
  ${If} $0 == $INSTDIR
    Delete "$SMPROGRAMS\FlowDesk.lnk"
    Delete "$DESKTOP\FlowDesk.lnk"
    DeleteRegKey HKCU "${APPKEY}"
  ${EndIf}
  !include "remove.nsh"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd

