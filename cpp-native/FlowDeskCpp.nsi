Unicode true
!include "MUI2.nsh"
!include "x64.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"
!ifndef BUILD_DIR
  !define BUILD_DIR "build"
!endif
!define APP_EXE "${BUILD_DIR}\FlowDeskCpp.exe"
!getdllversion "${APP_EXE}" FLOWDESK_
!define APP_VERSION "${FLOWDESK_1}.${FLOWDESK_2}.${FLOWDESK_3}"
Name "FlowDesk C++ Native ${APP_VERSION}"
OutFile "${BUILD_DIR}\FlowDesk-Cpp-Setup-x64.exe"
InstallDir "$LOCALAPPDATA\Programs\FlowDeskCpp"
RequestExecutionLevel user
SetCompressor /SOLID lzma
SetCompressorDictSize 16
BrandingText "Windows x64"
!define APPKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\FlowDeskCpp"
!define MUI_ICON "..\flow.ico"
!define MUI_UNICON "..\flow.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "欢迎安装 FlowDesk C++ 原生版"
!define MUI_WELCOMEPAGE_TEXT "安装位置$\r$\n$INSTDIR$\r$\n$\r$\n仅为当前用户安装。"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\FlowDeskCpp.exe"
!define MUI_FINISHPAGE_RUN_TEXT "启动 FlowDesk C++ 原生版"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH
!insertmacro MUI_LANGUAGE "SimpChinese"
VIProductVersion "${APP_VERSION}.${FLOWDESK_4}"
VIAddVersionKey "ProductVersion" "${APP_VERSION}"
VIAddVersionKey "CompanyName" "leecus"
VIAddVersionKey "FileDescription" "FlowDesk C++ Native 安装程序"
VIAddVersionKey "ProductName" "FlowDesk C++ Native"
VIAddVersionKey "FileVersion" "${APP_VERSION}"
VIAddVersionKey "LegalCopyright" "FlowDesk"
Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "FlowDesk C++ Native 需要 64 位 Windows。"
    Abort
  ${EndIf}
FunctionEnd
Section "FlowDesk C++ 主程序" App
  SectionIn RO
  SetShellVarContext current
  SetOutPath "$INSTDIR"
  File "${APP_EXE}"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\FlowDesk C++.lnk" "$INSTDIR\FlowDeskCpp.exe"
  WriteRegStr HKCU "${APPKEY}" "DisplayName" "FlowDesk C++ Native"
  WriteRegStr HKCU "${APPKEY}" "DisplayIcon" "$INSTDIR\FlowDeskCpp.exe"
  WriteRegStr HKCU "${APPKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${APPKEY}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr HKCU "${APPKEY}" "Publisher" "leecus"
  WriteRegStr HKCU "${APPKEY}" "URLInfoAbout" "https://github.com/leecus/flow-desk"
  WriteRegStr HKCU "${APPKEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${APPKEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${APPKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${APPKEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  WriteRegDWORD HKCU "${APPKEY}" "EstimatedSize" $0
SectionEnd
Section "桌面快捷方式" DesktopLink
  CreateShortcut "$DESKTOP\FlowDesk C++.lnk" "$INSTDIR\FlowDeskCpp.exe"
SectionEnd
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
!insertmacro MUI_DESCRIPTION_TEXT ${App} "安装 FlowDesk C++ 原生版并添加开始菜单快捷方式。"
!insertmacro MUI_DESCRIPTION_TEXT ${DesktopLink} "在当前用户桌面创建 FlowDesk C++ 快捷方式。"
!insertmacro MUI_FUNCTION_DESCRIPTION_END
Section "Uninstall"
  SetShellVarContext current
  ReadRegStr $0 HKCU "${APPKEY}" "InstallLocation"
  ${If} $0 == $INSTDIR
    Delete "$SMPROGRAMS\FlowDesk C++.lnk"
    Delete "$DESKTOP\FlowDesk C++.lnk"
    DeleteRegKey HKCU "${APPKEY}"
  ${EndIf}
  Delete "$INSTDIR\FlowDeskCpp.exe"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
