; AIGirl Windows x64 NSIS Installer / Updater / Uninstaller
; Built with NSIS 3.x (64-bit Unicode, /INPUTCHARSET UTF8)

Unicode True
Target amd64-unicode
SetCompressor lzma

!ifndef APP_VERSION
  !define APP_VERSION "0.1.0-OB"
!endif
!ifndef DISPLAY_VERSION
  !define DISPLAY_VERSION "v0.1.0-OB"
!endif
!ifndef FILE_VERSION
  !define FILE_VERSION "0.1.0.0"
!endif
!ifndef SOURCE_DIR
  !error "SOURCE_DIR must be defined"
!endif
!ifndef OUT_FILE
  !error "OUT_FILE must be defined"
!endif
!ifndef ICON_FILE
  !define ICON_FILE "${SOURCE_DIR}\icon.ico"
!endif

!define APP_NAME "AIGirl"
!define APP_PUBLISHER "AIGirl"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\AIGirl"
!define RUN_KEY "Software\Microsoft\Windows\CurrentVersion\Run"
!define RUN_VALUE "AIGirlMonitor"

Name "${APP_NAME} ${DISPLAY_VERSION}"
OutFile "${OUT_FILE}"
InstallDir "$LOCALAPPDATA\Programs\AIGirl"
InstallDirRegKey HKCU "${UNINST_KEY}" "InstallLocation"
RequestExecutionLevel user
ShowInstDetails show
ShowUnInstDetails show

VIProductVersion "${FILE_VERSION}"
VIFileVersion "${FILE_VERSION}"
VIAddVersionKey "ProductName" "${APP_NAME}"
VIAddVersionKey "CompanyName" "${APP_PUBLISHER}"
VIAddVersionKey "FileDescription" "AIGirl ${DISPLAY_VERSION} Installer"
VIAddVersionKey "FileVersion" "${APP_VERSION}"
VIAddVersionKey "ProductVersion" "${APP_VERSION}"
VIAddVersionKey "LegalCopyright" "AIGirl"

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "FileFunc.nsh"
!include "Sections.nsh"
!include "StrFunc.nsh"

${StrStr}
${UnStrStr}

; MUI2 settings
!define MUI_ABORTWARNING
!define MUI_ICON "${ICON_FILE}"
!define MUI_UNICON "${ICON_FILE}"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "$(TEXT_FINISH_RUN)"
!define MUI_FINISHPAGE_RUN_FUNCTION "LaunchAfterInstall"

; Installer pages
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

; Uninstaller pages
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

; Languages (Russian default, English fallback)
!insertmacro MUI_LANGUAGE "Russian"
!insertmacro MUI_LANGUAGE "English"

; Localized strings
LangString ERR_WIN64 ${LANG_RUSSIAN} "Для работы AIGirl требуется 64-разрядная Windows 10 или Windows 11."
LangString ERR_WIN64 ${LANG_ENGLISH} "AIGirl requires 64-bit Windows 10 or Windows 11."

LangString SEC_MAIN_NAME ${LANG_RUSSIAN} "AIGirl (обязательно)"
LangString SEC_MAIN_NAME ${LANG_ENGLISH} "AIGirl (required)"
LangString SEC_MAIN_DESC ${LANG_RUSSIAN} "Основные файлы AIGirl, библиотеки Qt6, звуки и все 23 персонажа."
LangString SEC_MAIN_DESC ${LANG_ENGLISH} "Core AIGirl files, Qt6 libraries, sounds, and all 23 characters."

LangString SEC_DESKTOP_NAME ${LANG_RUSSIAN} "Ярлык на рабочем столе"
LangString SEC_DESKTOP_NAME ${LANG_ENGLISH} "Desktop shortcut"
LangString SEC_DESKTOP_DESC ${LANG_RUSSIAN} "Создать ярлык AIGirl на рабочем столе."
LangString SEC_DESKTOP_DESC ${LANG_ENGLISH} "Create an AIGirl shortcut on the Desktop."

LangString SEC_AUTOSTART_NAME ${LANG_RUSSIAN} "Автозапуск при входе в Windows"
LangString SEC_AUTOSTART_NAME ${LANG_ENGLISH} "Start automatically on Windows sign-in"
LangString SEC_AUTOSTART_DESC ${LANG_RUSSIAN} "Автоматически запускать фоновый монитор aigirl-monitor.exe при входе в Windows."
LangString SEC_AUTOSTART_DESC ${LANG_ENGLISH} "Automatically start the background aigirl-monitor.exe service on Windows sign-in."

LangString TEXT_FINISH_RUN ${LANG_RUSSIAN} "Запустить AIGirl после установки"
LangString TEXT_FINISH_RUN ${LANG_ENGLISH} "Launch AIGirl after installation"

LangString SHORTCUT_MASCOT_ONLY ${LANG_RUSSIAN} "AIGirl (только маскот)"
LangString SHORTCUT_MASCOT_ONLY ${LANG_ENGLISH} "AIGirl (mascot only)"

LangString SHORTCUT_UNINSTALL ${LANG_RUSSIAN} "Удалить AIGirl"
LangString SHORTCUT_UNINSTALL ${LANG_ENGLISH} "Uninstall AIGirl"

LangString MSG_UPDATE_DETECTED ${LANG_RUSSIAN} "Обновление AIGirl: $PREV_VERSION -> ${DISPLAY_VERSION}"
LangString MSG_UPDATE_DETECTED ${LANG_ENGLISH} "Updating AIGirl: $PREV_VERSION -> ${DISPLAY_VERSION}"

LangString MSG_STOP_MONITOR ${LANG_RUSSIAN} "Обнаружен запущенный aigirl-monitor.exe — остановка..."
LangString MSG_STOP_MONITOR ${LANG_ENGLISH} "Running aigirl-monitor.exe detected — stopping..."

LangString MSG_STOP_APP ${LANG_RUSSIAN} "Обнаружен запущенный ai-girl.exe — закрытие..."
LangString MSG_STOP_APP ${LANG_ENGLISH} "Running ai-girl.exe detected — closing..."

LangString MSG_FORCE_APP ${LANG_RUSSIAN} "Принудительное завершение ai-girl.exe..."
LangString MSG_FORCE_APP ${LANG_ENGLISH} "Force-closing ai-girl.exe..."

LangString MSG_APP_STOPPED ${LANG_RUSSIAN} "Процессы AIGirl успешно остановлены."
LangString MSG_APP_STOPPED ${LANG_ENGLISH} "AIGirl processes stopped cleanly."

LangString MSG_REMOVE_SETTINGS ${LANG_RUSSIAN} "Удалить также пользовательские настройки и палитры в %APPDATA%\aigirl?"
LangString MSG_REMOVE_SETTINGS ${LANG_ENGLISH} "Also remove user settings and custom palettes in %APPDATA%\aigirl?"

; Installer state variables
Var PREV_VERSION
Var WAS_APP_RUNNING
Var WAS_MONITOR_RUNNING
Var AUTOSTART_SELECTED
Var POST_LAUNCH_HANDLED
Var FORCE_RELAUNCH
Var RELAUNCH_WELCOME

; ============================================================================
; Hidden process detection & shutdown helpers (zero visible console windows)
; ============================================================================

Function WriteUpdateLog
  Exch $R0
  Push $R1
  CreateDirectory "$TEMP\aigirl-update"
  FileOpen $R1 "$TEMP\aigirl-update\install.log" a
  ${If} $R1 != ""
    FileSeek $R1 0 END
    FileWrite $R1 "$R0$\r$\n"
    FileClose $R1
  ${EndIf}
  Pop $R1
  Pop $R0
FunctionEnd

Function IsProcessRunning
  Exch $R0 ; input: image name (e.g. ai-girl.exe)
  Push $R1
  Push $R2
  nsExec::ExecToStack /TIMEOUT=4000 '"$SYSDIR\tasklist.exe" /FI "IMAGENAME eq $R0" /NH'
  Pop $R1
  Pop $R2
  ${StrStr} $R1 $R2 $R0
  ${If} $R1 != ""
    StrCpy $R0 "1"
  ${Else}
    StrCpy $R0 "0"
  ${EndIf}
  Pop $R2
  Pop $R1
  Exch $R0
FunctionEnd

Function StopRunningProcesses
  Push $0
  Push $1

  ; 1) Stop aigirl-monitor.exe FIRST so it cannot respawn ai-girl.exe while updating.
  ; IMPORTANT: Do NOT pass /T to taskkill, because if Setup.exe was spawned by ai-girl.exe,
  ; Windows preserves ParentProcessId and /T would kill the installer itself!
  Push "aigirl-monitor.exe"
  Call IsProcessRunning
  Pop $0
  ${If} $0 == "1"
    StrCpy $WAS_MONITOR_RUNNING "1"
    DetailPrint "$(MSG_STOP_MONITOR)"
    nsExec::ExecToStack /TIMEOUT=4000 '"$SYSDIR\taskkill.exe" /F /IM "aigirl-monitor.exe"'
    Pop $0
    Pop $1
    StrCpy $1 0
    ${DoWhile} $1 < 25
      Sleep 200
      Push "aigirl-monitor.exe"
      Call IsProcessRunning
      Pop $0
      ${If} $0 == "0"
        ${ExitDo}
      ${EndIf}
      ${If} $1 == 10
        nsExec::ExecToStack /TIMEOUT=4000 '"$SYSDIR\taskkill.exe" /F /IM "aigirl-monitor.exe"'
        Pop $0
        Pop $0
      ${EndIf}
      IntOp $1 $1 + 1
    ${Loop}
  ${EndIf}

  ; 2) Gracefully stop ai-girl.exe, then force-kill ONLY ai-girl.exe (never /T!), and wait until exited
  Push "ai-girl.exe"
  Call IsProcessRunning
  Pop $0
  ${If} $0 == "1"
    StrCpy $WAS_APP_RUNNING "1"
    DetailPrint "$(MSG_STOP_APP)"
    ${If} ${FileExists} "$INSTDIR\ai-girl.exe"
      nsExec::ExecToStack /TIMEOUT=3000 '"$INSTDIR\ai-girl.exe" --quit'
      Pop $0
      Pop $1
    ${EndIf}
    StrCpy $1 0
    ${DoWhile} $1 < 15
      Sleep 200
      Push "ai-girl.exe"
      Call IsProcessRunning
      Pop $0
      ${If} $0 == "0"
        ${ExitDo}
      ${EndIf}
      IntOp $1 $1 + 1
    ${Loop}

    Push "ai-girl.exe"
    Call IsProcessRunning
    Pop $0
    ${If} $0 == "1"
      DetailPrint "$(MSG_FORCE_APP)"
      nsExec::ExecToStack /TIMEOUT=4000 '"$SYSDIR\taskkill.exe" /F /IM "ai-girl.exe"'
      Pop $0
      Pop $1
      StrCpy $1 0
      ${DoWhile} $1 < 25
        Sleep 200
        Push "ai-girl.exe"
        Call IsProcessRunning
        Pop $0
        ${If} $0 == "0"
          ${ExitDo}
        ${EndIf}
        IntOp $1 $1 + 1
      ${Loop}
    ${EndIf}
  ${EndIf}

  ; 3) Re-verify aigirl-monitor.exe did not respawn during shutdown
  Push "aigirl-monitor.exe"
  Call IsProcessRunning
  Pop $0
  ${If} $0 == "1"
    nsExec::ExecToStack /TIMEOUT=4000 '"$SYSDIR\taskkill.exe" /F /IM "aigirl-monitor.exe"'
    Pop $0
    Pop $1
    Sleep 400
  ${EndIf}

  ${If} $WAS_APP_RUNNING == "1"
  ${OrIf} $WAS_MONITOR_RUNNING == "1"
    ; Give Windows a brief moment to release file handles before overwriting DLLs/EXEs
    Sleep 500
    DetailPrint "$(MSG_APP_STOPPED)"
  ${EndIf}

  Pop $1
  Pop $0
FunctionEnd

Function un.IsProcessRunning
  Exch $R0
  Push $R1
  Push $R2
  nsExec::ExecToStack /TIMEOUT=4000 '"$SYSDIR\tasklist.exe" /FI "IMAGENAME eq $R0" /NH'
  Pop $R1
  Pop $R2
  ${UnStrStr} $R1 $R2 $R0
  ${If} $R1 != ""
    StrCpy $R0 "1"
  ${Else}
    StrCpy $R0 "0"
  ${EndIf}
  Pop $R2
  Pop $R1
  Exch $R0
FunctionEnd

Function un.StopRunningProcesses
  Push $0
  Push $1

  Push "aigirl-monitor.exe"
  Call un.IsProcessRunning
  Pop $0
  ${If} $0 == "1"
    DetailPrint "$(MSG_STOP_MONITOR)"
    nsExec::ExecToStack /TIMEOUT=4000 '"$SYSDIR\taskkill.exe" /F /IM "aigirl-monitor.exe"'
    Pop $0
    Pop $1
    StrCpy $1 0
    ${DoWhile} $1 < 25
      Sleep 200
      Push "aigirl-monitor.exe"
      Call un.IsProcessRunning
      Pop $0
      ${If} $0 == "0"
        ${ExitDo}
      ${EndIf}
      IntOp $1 $1 + 1
    ${Loop}
  ${EndIf}

  Push "ai-girl.exe"
  Call un.IsProcessRunning
  Pop $0
  ${If} $0 == "1"
    DetailPrint "$(MSG_STOP_APP)"
    ${If} ${FileExists} "$INSTDIR\ai-girl.exe"
      nsExec::ExecToStack /TIMEOUT=3000 '"$INSTDIR\ai-girl.exe" --quit'
      Pop $0
      Pop $1
    ${EndIf}
    StrCpy $1 0
    ${DoWhile} $1 < 15
      Sleep 200
      Push "ai-girl.exe"
      Call un.IsProcessRunning
      Pop $0
      ${If} $0 == "0"
        ${ExitDo}
      ${EndIf}
      IntOp $1 $1 + 1
    ${Loop}

    Push "ai-girl.exe"
    Call un.IsProcessRunning
    Pop $0
    ${If} $0 == "1"
      DetailPrint "$(MSG_FORCE_APP)"
      nsExec::ExecToStack /TIMEOUT=4000 '"$SYSDIR\taskkill.exe" /F /IM "ai-girl.exe"'
      Pop $0
      Pop $1
      StrCpy $1 0
      ${DoWhile} $1 < 25
        Sleep 200
        Push "ai-girl.exe"
        Call un.IsProcessRunning
        Pop $0
        ${If} $0 == "0"
          ${ExitDo}
        ${EndIf}
        IntOp $1 $1 + 1
      ${Loop}
    ${EndIf}
  ${EndIf}

  Sleep 350
  Pop $1
  Pop $0
FunctionEnd

; ============================================================================
; Sections
; ============================================================================

Section "$(SEC_MAIN_NAME)" SecMain
  SectionIn RO

  ${If} $PREV_VERSION != ""
    DetailPrint "$(MSG_UPDATE_DETECTED)"
  ${EndIf}

  ; Always stop running monitor & app cleanly before writing files
  Call StopRunningProcesses

  ; Clean up any stale/duplicate Run registry keys or Startup folder entries from older versions
  DeleteRegValue HKCU "${RUN_KEY}" "AIGirl"
  DeleteRegValue HKCU "${RUN_KEY}" "AIGirlCompanion"
  DeleteRegValue HKCU "${RUN_KEY}" "ai-girl"
  Delete "$SMSTARTUP\AIGirl.lnk"
  Delete "$SMSTARTUP\AIGirlMonitor.lnk"

  SetOutPath "$INSTDIR"
  File /r "${SOURCE_DIR}\*.*"

  ; Create a version-stamped icon file so Windows Explorer / Desktop / Start Menu
  ; do not serve a stale cached icon for "$INSTDIR\icon.ico" after an upgrade.
  Delete "$INSTDIR\icon-v*.ico"
  Delete "$INSTDIR\icon-0*.ico"
  CopyFiles /SILENT "$INSTDIR\icon.ico" "$INSTDIR\icon-${APP_VERSION}.ico"

  ; Start Menu shortcuts (delete old ones first so Explorer picks up the updated icon)
  Delete "$SMPROGRAMS\AIGirl\AIGirl.lnk"
  Delete "$SMPROGRAMS\AIGirl\$(SHORTCUT_MASCOT_ONLY).lnk"
  Delete "$SMPROGRAMS\AIGirl\$(SHORTCUT_UNINSTALL).lnk"
  CreateDirectory "$SMPROGRAMS\AIGirl"
  CreateShortcut "$SMPROGRAMS\AIGirl\AIGirl.lnk" "$INSTDIR\ai-girl.exe" "" "$INSTDIR\icon-${APP_VERSION}.ico" 0
  CreateShortcut "$SMPROGRAMS\AIGirl\$(SHORTCUT_MASCOT_ONLY).lnk" "$INSTDIR\ai-girl.exe" "--no-welcome" "$INSTDIR\icon-${APP_VERSION}.ico" 0
  CreateShortcut "$SMPROGRAMS\AIGirl\$(SHORTCUT_UNINSTALL).lnk" "$INSTDIR\Uninstall.exe" "" "$INSTDIR\icon-${APP_VERSION}.ico" 0

  ; Write uninstaller and Apps & Features metadata
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0

  WriteRegStr HKCU "${UNINST_KEY}" "DisplayName" "${APP_NAME} ${DISPLAY_VERSION}"
  WriteRegStr HKCU "${UNINST_KEY}" "DisplayVersion" "${DISPLAY_VERSION}"
  WriteRegStr HKCU "${UNINST_KEY}" "Publisher" "${APP_PUBLISHER}"
  WriteRegStr HKCU "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\icon-${APP_VERSION}.ico"
  WriteRegStr HKCU "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoRepair" 1
  WriteRegDWORD HKCU "${UNINST_KEY}" "EstimatedSize" $0
SectionEnd

Section "$(SEC_DESKTOP_NAME)" SecDesktop
  Delete "$DESKTOP\AIGirl.lnk"
  CreateShortcut "$DESKTOP\AIGirl.lnk" "$INSTDIR\ai-girl.exe" "" "$INSTDIR\icon-${APP_VERSION}.ico" 0
SectionEnd

Section "$(SEC_AUTOSTART_NAME)" SecAutostart
  StrCpy $AUTOSTART_SELECTED "1"
  WriteRegStr HKCU "${RUN_KEY}" "${RUN_VALUE}" '"$INSTDIR\aigirl-monitor.exe"'
SectionEnd

Section -SyncAutostart
  ${If} $AUTOSTART_SELECTED != "1"
    DeleteRegValue HKCU "${RUN_KEY}" "${RUN_VALUE}"
  ${EndIf}
SectionEnd

Section -RefreshShellIcons
  ; Notify Explorer / shell to reload shortcut & executable icons immediately without restarting Explorer.
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
  ${If} ${FileExists} "$SYSDIR\ie4uinit.exe"
    nsExec::ExecToStack /TIMEOUT=4000 '"$SYSDIR\ie4uinit.exe" -show'
    Pop $0
    Pop $1
  ${EndIf}
SectionEnd

; Section descriptions on Components page
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "$(SEC_MAIN_DESC)"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "$(SEC_DESKTOP_DESC)"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecAutostart} "$(SEC_AUTOSTART_DESC)"
!insertmacro MUI_FUNCTION_DESCRIPTION_END

; ============================================================================
; Post-install launch (guaranteed single instance, app started before monitor)
; ============================================================================

Function WaitAndLaunchApp
  SetOutPath "$INSTDIR"

  ; Wait briefly if a previous ai-girl.exe instance is still finishing shutdown
  StrCpy $1 0
  ${DoWhile} $1 < 15
    Push "ai-girl.exe"
    Call IsProcessRunning
    Pop $0
    ${If} $0 == "0"
      ${ExitDo}
    ${EndIf}
    Sleep 200
    IntOp $1 $1 + 1
  ${Loop}

  Push "launch check: still_running=$0 prev=$PREV_VERSION force=$FORCE_RELAUNCH was_app=$WAS_APP_RUNNING welcome=$RELAUNCH_WELCOME"
  Call WriteUpdateLog

  ${If} $PREV_VERSION != ""
  ${OrIf} $FORCE_RELAUNCH == "1"
  ${OrIf} $WAS_APP_RUNNING == "1"
    StrCpy $2 "--just-updated --welcome"
  ${Else}
    StrCpy $2 "--welcome"
  ${EndIf}

  ClearErrors
  Exec '"$INSTDIR\ai-girl.exe" $2'
  IfErrors exec_fallback exec_ok

  exec_fallback:
    Push "Exec failed, trying ExecShell open with args=$2"
    Call WriteUpdateLog
    ClearErrors
    ExecShell "open" "$INSTDIR\ai-girl.exe" "$2"
    IfErrors 0 exec_ok
    Push "ExecShell also failed"
    Call WriteUpdateLog
    Goto after_exec

  exec_ok:
    Push "launched ai-girl.exe with args=$2"
    Call WriteUpdateLog

  after_exec:
  ; Give ai-girl.exe time to claim its single-instance lock and open the window before starting monitor
  ${If} $AUTOSTART_SELECTED == "1"
  ${OrIf} $WAS_MONITOR_RUNNING == "1"
    Sleep 2000
    Push "aigirl-monitor.exe"
    Call IsProcessRunning
    Pop $0
    ${If} $0 == "0"
      Exec '"$INSTDIR\aigirl-monitor.exe"'
      Push "launched aigirl-monitor.exe"
      Call WriteUpdateLog
    ${EndIf}
  ${EndIf}
FunctionEnd

Function LaunchAfterInstall
  StrCpy $POST_LAUNCH_HANDLED "1"
  Call WaitAndLaunchApp
FunctionEnd

Function .onInit
  SetRegView 64

  ${IfNot} ${RunningX64}
    MessageBox MB_OK|MB_ICONSTOP "$(ERR_WIN64)"
    Abort
  ${EndIf}

  ${IfNot} ${AtLeastWin10}
    MessageBox MB_OK|MB_ICONSTOP "$(ERR_WIN64)"
    Abort
  ${EndIf}

  StrCpy $WAS_APP_RUNNING "0"
  StrCpy $WAS_MONITOR_RUNNING "0"
  StrCpy $AUTOSTART_SELECTED "0"
  StrCpy $POST_LAUNCH_HANDLED "0"
  StrCpy $FORCE_RELAUNCH "0"
  StrCpy $RELAUNCH_WELCOME "0"

  ${GetParameters} $0
  ${GetOptions} $0 "/RELAUNCH=" $1
  ${If} $1 == "1"
    StrCpy $FORCE_RELAUNCH "1"
  ${Else}
    ${StrStr} $1 $0 "RELAUNCH=1"
    ${If} $1 != ""
      StrCpy $FORCE_RELAUNCH "1"
    ${EndIf}
  ${EndIf}

  ${GetOptions} $0 "/WELCOME=" $1
  ${If} $1 == "1"
    StrCpy $RELAUNCH_WELCOME "1"
  ${Else}
    ${StrStr} $1 $0 "WELCOME=1"
    ${If} $1 != ""
      StrCpy $RELAUNCH_WELCOME "1"
    ${EndIf}
  ${EndIf}

  ReadRegStr $PREV_VERSION HKCU "${UNINST_KEY}" "DisplayVersion"

  CreateDirectory "$TEMP\aigirl-update"
  Delete "$TEMP\aigirl-update\install.log"
  Push "onInit: version=${DISPLAY_VERSION} prev=$PREV_VERSION params=[$0] force=$FORCE_RELAUNCH welcome=$RELAUNCH_WELCOME"
  Call WriteUpdateLog

  ; On update, preserve user's existing autostart & desktop shortcut choices
  ${If} $PREV_VERSION != ""
    ReadRegStr $0 HKCU "${RUN_KEY}" "${RUN_VALUE}"
    ${If} $0 == ""
      !insertmacro UnselectSection ${SecAutostart}
    ${EndIf}
    ${IfNot} ${FileExists} "$DESKTOP\AIGirl.lnk"
      !insertmacro UnselectSection ${SecDesktop}
    ${EndIf}
  ${EndIf}
FunctionEnd

Function .onInstSuccess
  ; Handle silent (/S) updates and interactive installs where user unchecked "Launch AIGirl"
  ${If} $POST_LAUNCH_HANDLED != "1"
    ${If} ${Silent}
      ${If} $WAS_APP_RUNNING == "1"
      ${OrIf} $FORCE_RELAUNCH == "1"
      ${OrIf} $PREV_VERSION != ""
        Call WaitAndLaunchApp
      ${Else}
        ${If} $AUTOSTART_SELECTED == "1"
        ${OrIf} $WAS_MONITOR_RUNNING == "1"
          Push "aigirl-monitor.exe"
          Call IsProcessRunning
          Pop $0
          ${If} $0 == "0"
            Exec '"$INSTDIR\aigirl-monitor.exe"'
          ${EndIf}
        ${EndIf}
      ${EndIf}
    ${Else}
      ${If} $AUTOSTART_SELECTED == "1"
      ${OrIf} $WAS_MONITOR_RUNNING == "1"
        Push "aigirl-monitor.exe"
        Call IsProcessRunning
        Pop $0
        ${If} $0 == "0"
          Exec '"$INSTDIR\aigirl-monitor.exe"'
        ${EndIf}
      ${EndIf}
    ${EndIf}
  ${EndIf}
  Push "onInstSuccess done"
  Call WriteUpdateLog
FunctionEnd

; ============================================================================
; Uninstaller
; ============================================================================

Function un.onInit
  SetRegView 64
FunctionEnd

Section "Uninstall"
  Call un.StopRunningProcesses

  ; Remove autostart entries (current + any legacy names)
  DeleteRegValue HKCU "${RUN_KEY}" "${RUN_VALUE}"
  DeleteRegValue HKCU "${RUN_KEY}" "AIGirl"
  DeleteRegValue HKCU "${RUN_KEY}" "AIGirlCompanion"
  DeleteRegValue HKCU "${RUN_KEY}" "ai-girl"
  Delete "$SMSTARTUP\AIGirl.lnk"
  Delete "$SMSTARTUP\AIGirlMonitor.lnk"

  ; Remove shortcuts
  Delete "$DESKTOP\AIGirl.lnk"
  RMDir /r "$SMPROGRAMS\AIGirl"

  ; Remove Uninstall registry key
  DeleteRegKey HKCU "${UNINST_KEY}"

  ; Remove installed files safely
  RMDir /r "$INSTDIR\assets"
  RMDir /r "$INSTDIR\plugins"
  RMDir /r "$INSTDIR\sounds"
  RMDir /r "$INSTDIR\sprites"
  Delete "$INSTDIR\*.exe"
  Delete "$INSTDIR\*.dll"
  Delete "$INSTDIR\qt.conf"
  Delete "$INSTDIR\quotes.json"
  Delete "$INSTDIR\icon.ico"
  Delete "$INSTDIR\icon-*.ico"
  Delete "$INSTDIR\icon.png"
  Delete "$INSTDIR\VERSION"
  RMDir "$INSTDIR"

  ; Optionally remove user config in %APPDATA%\aigirl (only in interactive uninstall)
  IfSilent skip_settings
  ${If} ${FileExists} "$APPDATA\aigirl\*.*"
    MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "$(MSG_REMOVE_SETTINGS)" IDYES remove_settings IDNO skip_settings
    remove_settings:
      RMDir /r "$APPDATA\aigirl"
  ${EndIf}
  skip_settings:
SectionEnd
