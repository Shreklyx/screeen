; Zeylu for Windows (native) – installer. For this user only (no administrator rights),
; into %LOCALAPPDATA%\Programs\ScreenShare, with Start menu and desktop shortcuts.
;   makensis /DVERSION=2.0.123 /DEXE=path\ScreenShare.exe /DOUT=ScreenShare-Setup.exe installer.nsi
; With /DCHANNEL=teszt (an EXE made with cmake -DSS_CHANNEL=teszt): the installer of a test build, which is another app
; to the computer (core/channel.h) – beside the released one, never in its place.
; Silent: ScreenShare-Setup.exe /S  (the in-app update adds /run: the app starts when done)
; It also replaces the earlier Screen Share (Electron): that app's own updater runs this installer
; (--updated /S --force-run), and its per-user install is removed before this one goes in.

Unicode true
!include "MUI2.nsh"
!include "FileFunc.nsh"

!ifndef VERSION
  !define VERSION "2.2.0"
!endif
!define UNINSTALL_KEYS "Software\Microsoft\Windows\CurrentVersion\Uninstall"
!ifdef CHANNEL
  !if "${CHANNEL}" != "teszt"
    !error "CHANNEL is teszt, or not given at all (the released app)"
  !endif
  !define APP "Zeylu Teszt"
  !define PLACE "ZeyluTeszt"
  !define PROGRAM "ZeyluTeszt.exe"
  !define WINDOW "ZeyluTeszt"
  !define UNINST "${UNINSTALL_KEYS}\ZeyluTeszt"
!else
  !define APP "Zeylu"
  !define PLACE "ScreenShare"
  !define PROGRAM "ScreenShare.exe"
  !define WINDOW "ScreenShare"
  !define UNINST "${UNINSTALL_KEYS}\ScreenShareNative"
!endif

Name "${APP}"
OutFile "${OUT}"
InstallDir "$LOCALAPPDATA\Programs\${PLACE}"
RequestExecutionLevel user
SetCompressor /SOLID lzma
BrandingText "${APP} ${VERSION}"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${APP}"
VIAddVersionKey "FileDescription" "${APP} – telepítő"
VIAddVersionKey "LegalCopyright" "Copyright (C) 2026 mozizas.hu"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"

; the Electron app (electron-builder, per user): its key is a UUID v5 of its app id
!define ELECTRON_KEY "Software\f099d69f-07c3-529a-ae81-aacc543a1020"
!define ELECTRON_UNINSTALLER "Uninstall Screen Share.exe"
!define MUI_ICON "app.ico"
!define MUI_UNICON "app.ico"
!define MUI_FINISHPAGE_RUN "$INSTDIR\${PROGRAM}"
!define MUI_FINISHPAGE_RUN_TEXT "${APP} indítása"

!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Hungarian"

Section "${APP}"
!ifndef CHANNEL
  ; the Electron app first (its uninstaller would take the shortcuts made below): silently, in
  ; place (_?=), so that it has finished before this goes on
  ReadRegStr $9 HKCU "${ELECTRON_KEY}" "InstallLocation"
  StrCmp $9 "" 0 +2
    StrCpy $9 "$LOCALAPPDATA\Programs\screenshare-desktop"
  IfFileExists "$9\${ELECTRON_UNINSTALLER}" 0 noElectron
    ExecWait '"$9\${ELECTRON_UNINSTALLER}" /S /currentuser _?=$9'
    Delete "$9\${ELECTRON_UNINSTALLER}"
    RMDir /r "$9"
  noElectron:
!endif
  SetOutPath "$INSTDIR"
  ; the app's windows (there may be several) end: each, asked with WM_APP+6, ends its session and closes
  StrCpy $2 0
  closeWindows:
    FindWindow $1 "${WINDOW}"
    StrCmp $1 0 closed
    SendMessage $1 0x8006 0 0 /TIMEOUT=3000
    Sleep 150
    IntOp $2 $2 + 1
    IntCmp $2 30 closed
    Goto closeWindows
  closed:
  ; the app that started this update closes itself: wait until its file is free
  StrCpy $0 0
  retry:
    ClearErrors
    Delete "$INSTDIR\${PROGRAM}"
    IfErrors 0 free
    IntOp $0 $0 + 1
    IntCmp $0 50 free
    Sleep 200
    Goto retry
  free:
  File "/oname=${PROGRAM}" "${EXE}"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
!ifndef CHANNEL
  ; On upgrades only, retire the two shortcuts created by the original native installer.
  ReadRegStr $0 HKCU "${UNINST}" "DisplayName"
  StrCmp $0 "Screen Share" 0 newShortcuts
  ReadRegStr $0 HKCU "${UNINST}" "DisplayIcon"
  StrCmp $0 "$INSTDIR\ScreenShare.exe" 0 newShortcuts
  Delete "$SMPROGRAMS\Screen Share.lnk"
  Delete "$DESKTOP\Screen Share.lnk"
  newShortcuts:
!endif
  CreateShortcut "$SMPROGRAMS\${APP}.lnk" "$INSTDIR\${PROGRAM}"
  CreateShortcut "$DESKTOP\${APP}.lnk" "$INSTDIR\${PROGRAM}"
  ; (the program's name is the same as before: without this, Explorer goes on showing the icon it remembers)
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
  WriteRegStr HKCU "${UNINST}" "DisplayName" "${APP}"
  WriteRegStr HKCU "${UNINST}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINST}" "Publisher" "Zeylu"
  WriteRegStr HKCU "${UNINST}" "DisplayIcon" "$INSTDIR\${PROGRAM}"
  WriteRegStr HKCU "${UNINST}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${UNINST}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNINST}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINST}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $1 $2 $3
  WriteRegDWORD HKCU "${UNINST}" "EstimatedSize" $1
  ; an in-app update (/run) or the Electron app's (--force-run): start the new version
  ${GetParameters} $R0
  ${GetOptions} $R0 "/run" $R1
  IfErrors 0 run
  ${GetOptions} $R0 "--force-run" $R1
  IfErrors done
  run:
    Exec '"$INSTDIR\${PROGRAM}"'
  done:
SectionEnd

Section "Uninstall"
  StrCpy $2 0
  closeWindows:
    FindWindow $1 "${WINDOW}"
    StrCmp $1 0 closed
    SendMessage $1 0x8006 0 0 /TIMEOUT=3000
    Sleep 150
    IntOp $2 $2 + 1
    IntCmp $2 30 closed
    Goto closeWindows
  closed:
  Sleep 300
  Delete "$INSTDIR\${PROGRAM}"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\${APP}.lnk"
  Delete "$DESKTOP\${APP}.lnk"
  DeleteRegKey HKCU "${UNINST}"
!ifdef CHANNEL
  ; (a test leaves nothing behind: its settings, the test server's account in them, and its notes of what was copied –
  ;  only what it wrote itself, by name: whatever else is in the folder stays, and the folder with it)
  DeleteRegKey HKCU "Software\ZeyluTeszt"
  Delete "$LOCALAPPDATA\Zeylu Teszt\files\*.open"
  Delete "$LOCALAPPDATA\Zeylu Teszt\files\*.over"
  Delete "$LOCALAPPDATA\Zeylu Teszt\files\*.in"
  Delete "$LOCALAPPDATA\Zeylu Teszt\files\start.state"
  Delete "$LOCALAPPDATA\Zeylu Teszt\files\start.known"
  Delete "$LOCALAPPDATA\Zeylu Teszt\files\start.new"
  RMDir "$LOCALAPPDATA\Zeylu Teszt\files"
  RMDir "$LOCALAPPDATA\Zeylu Teszt"
!endif
SectionEnd
