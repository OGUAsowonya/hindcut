; Hindcut installer. Installs for the current user only, so it needs no administrator rights.
Unicode true
!include MUI2.nsh
!include LogicLib.nsh
Name "Hindcut"
OutFile "..\out\Hindcut Setup.exe"
InstallDir "$LOCALAPPDATA\Programs\Hindcut"
RequestExecutionLevel user
SetCompressor /SOLID lzma
VIProductVersion 0.14.1.0
VIAddVersionKey ProductName "Hindcut"
VIAddVersionKey FileDescription "Hindcut installer"
VIAddVersionKey FileVersion "0.14.1"
VIAddVersionKey LegalCopyright ""
!define MUI_ICON "..\assets\recording.ico"
!define MUI_UNICON "..\assets\paused.ico"
!define MUI_FINISHPAGE_RUN "$INSTDIR\Hindcut.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Open Hindcut"
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"
!define UN "Software\Microsoft\Windows\CurrentVersion\Uninstall\Hindcut"

!macro CloseApp
  ${For} $1 1 20
    FindWindow $0 "HindcutApp"
    ${If} $0 = 0
      ${Break}
    ${EndIf}
    SendMessage $0 32774 0 0 /TIMEOUT=5000
    Sleep 300
  ${Next}
  again:
  FindWindow $0 "HindcutApp"
  ${If} $0 <> 0
    MessageBox MB_RETRYCANCEL|MB_ICONINFORMATION "Hindcut is still running. Right-click its icon next to the clock, choose Quit Hindcut, then press Retry." /SD IDCANCEL IDRETRY again
    Abort
  ${EndIf}
  Sleep 500
!macroend

Section
  !insertmacro CloseApp
  SetOutPath "$INSTDIR"
  File "..\out\Hindcut.exe"
  File "..\third_party\WebView2Loader.dll"
  File "THIRD-PARTY.txt"
  SetOutPath "$INSTDIR\ui"
  File "..\ui\*.*"
  SetOutPath "$INSTDIR"
  Delete "$INSTDIR\ui\bricolage.woff2"
  Delete "$INSTDIR\ui\LICENSE-bricolage.txt"
  CreateShortcut "$SMPROGRAMS\Hindcut.lnk" "$INSTDIR\Hindcut.exe"
  CreateShortcut "$DESKTOP\Hindcut.lnk" "$INSTDIR\Hindcut.exe"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteRegStr HKCU "${UN}" "DisplayName" "Hindcut"
  WriteRegStr HKCU "${UN}" "DisplayVersion" "0.14.1"
  WriteRegStr HKCU "${UN}" "DisplayIcon" "$INSTDIR\Hindcut.exe"
  WriteRegStr HKCU "${UN}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKCU "${UN}" "NoModify" 1
  WriteRegDWORD HKCU "${UN}" "NoRepair" 1
  SectionGetSize 0 $0
  WriteRegDWORD HKCU "${UN}" "EstimatedSize" $0
SectionEnd

Section Uninstall
  !insertmacro CloseApp
  Delete "$INSTDIR\Hindcut.exe"
  Delete "$INSTDIR\WebView2Loader.dll"
  Delete "$INSTDIR\THIRD-PARTY.txt"
  Delete "$INSTDIR\ui\index.html"
  Delete "$INSTDIR\ui\archivo.woff2"
  Delete "$INSTDIR\ui\instrument.woff2"
  Delete "$INSTDIR\ui\LICENSE-archivo.txt"
  Delete "$INSTDIR\ui\LICENSE-instrument.txt"
  RMDir "$INSTDIR\ui"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\Hindcut.lnk"
  Delete "$DESKTOP\Hindcut.lnk"
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "Hindcut"
  DeleteRegKey HKCU "${UN}"
  ; Settings, log and page cache. Clips in the Videos folder are never touched.
  Delete "$LOCALAPPDATA\Hindcut\settings.ini"
  Delete "$LOCALAPPDATA\Hindcut\log.txt"
  Delete "$LOCALAPPDATA\Hindcut\avatar.png"
  Delete "$LOCALAPPDATA\Hindcut\favourites.txt"
  RMDir /r "$LOCALAPPDATA\Hindcut\EBWebView"
  RMDir "$LOCALAPPDATA\Hindcut"
SectionEnd
