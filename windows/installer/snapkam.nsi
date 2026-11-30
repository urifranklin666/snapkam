; SnapKam's Windows installer (NSIS 3, Modern UI 2).
;
;   makensis -DVERSION=0.1.0 -DDIST=path\to\dist\SnapKam -DOUTFILE=SnapKam-Setup.exe windows/installer/snapkam.nsi
;
; windows/build-msys2.sh runs it once dist\SnapKam is staged. The installer
; puts SnapKam in Program Files, registers the SnapKam camera (64-bit for
; 64-bit apps, 32-bit for 32-bit ones) and adds it to Add or remove programs.
; The uninstaller takes the camera out again.

Unicode true
ManifestDPIAware true

!ifndef DIST
  !error "Give -DDIST= the staged dist\SnapKam folder."
!endif
!ifndef VERSION
  !define VERSION 0.1.0
!endif
!ifndef OUTFILE
  !define OUTFILE "SnapKam-Setup.exe"
!endif

!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\SnapKam"
!define CAMERA64 "snapkam-camera64.dll"
!define CAMERA32 "snapkam-camera32.dll"

!include "MUI2.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"

Name "SnapKam"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES64\SnapKam"
InstallDirRegKey HKLM "${UNINSTALL_KEY}" "InstallLocation"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
SetCompressorDictSize 64
BrandingText "SnapKam ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "SnapKam"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "SnapKam installer"
VIAddVersionKey "LegalCopyright" "SnapKam contributors, MIT License"

!define MUI_ICON "..\..\native\packaging\snapkam.ico"
!define MUI_UNICON "..\..\native\packaging\snapkam.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "This installs SnapKam, Lenses and live effects for your camera, and the SnapKam camera that video call apps can use.$\r$\n$\r$\nSnapKam's own effects work straight away. Lenses need Snap Camera's resource files, which SnapKam offers to download the first time you open it.$\r$\n$\r$\nVideo call apps that are open keep the SnapKam camera they have until you restart them."
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Open SnapKam"
!define MUI_FINISHPAGE_RUN_FUNCTION OpenSnapKamAsUser
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\THIRD-PARTY.txt"
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Show the third-party notices"
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${DIST}\LICENSE.txt"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
  ${IfNot} ${AtLeastWin10}
    MessageBox MB_ICONSTOP|MB_OK "SnapKam needs Windows 10 or later." /SD IDOK
    Abort
  ${EndIf}
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP|MB_OK "SnapKam needs 64-bit Windows." /SD IDOK
    Abort
  ${EndIf}
  SetRegView 64
  SetShellVarContext all
FunctionEnd

Function un.onInit
  SetRegView 64
  SetShellVarContext all
FunctionEnd

; "Open SnapKam" on the last page. The installer runs as administrator, and a
; program it started would too: what SnapKam downloads and imports would then
; belong to the Administrators group. Explorer, which runs as the signed-in
; user, starts it instead, as the Start menu would.
Function OpenSnapKamAsUser
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\snapkam.exe"'
FunctionEnd

; Waits until the installed SnapKam is closed, since a running program's files
; can be neither replaced nor removed. Windows refuses to open a file in use
; for writing, which is how this tells.
!macro WaitForSnapKamClosedFunction UN
Function ${UN}WaitForSnapKamClosed
  ${DoWhile} ${FileExists} "$INSTDIR\snapkam.exe"
    ClearErrors
    FileOpen $0 "$INSTDIR\snapkam.exe" a
    ${IfNot} ${Errors}
      FileClose $0
      ${Break}
    ${EndIf}
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "SnapKam is open. Close it, then click Retry.$\r$\n$\r$\nCancel stops here, before anything is changed." /SD IDCANCEL IDRETRY retry
    Abort "SnapKam is open."
  retry:
  ${Loop}
FunctionEnd
!macroend
!insertmacro WaitForSnapKamClosedFunction ""
!insertmacro WaitForSnapKamClosedFunction "un."

; Video call apps and browsers keep the camera's DLL loaded, and Windows does
; not let a file in use be replaced, only renamed. The old one is moved aside
; and goes once nothing holds it (at the latest when Windows restarts); those
; apps get the new camera when they next start.
!macro MoveAside FILE
  ${If} ${FileExists} "$INSTDIR\${FILE}"
    GetTempFileName $1 "$INSTDIR"
    Delete $1
    Rename "$INSTDIR\${FILE}" $1
    Delete /REBOOTOK $1
  ${EndIf}
!macroend

; Registers (or with /u, unregisters) both camera DLLs in $INSTDIR. The
; 64-bit regsvr32 is reached with file system redirection off; the 32-bit
; one lives in SysWOW64.
!macro CameraRegistration UN FLAGS RESULT
  ${DisableX64FSRedirection}
  ExecWait '"$WINDIR\System32\regsvr32.exe" /s ${FLAGS} "$INSTDIR\${CAMERA64}"' ${RESULT}
  ${EnableX64FSRedirection}
  ExecWait '"$WINDIR\SysWOW64\regsvr32.exe" /s ${FLAGS} "$INSTDIR\${CAMERA32}"'
!macroend

Section "SnapKam (required)" SectionProgram
  SectionIn RO
  SetOutPath "$INSTDIR"
  Call WaitForSnapKamClosed
  ; An earlier version's camera is taken out before its files are replaced.
  ${If} ${FileExists} "$INSTDIR\${CAMERA64}"
    !insertmacro CameraRegistration "" "/u" $0
  ${EndIf}
  !insertmacro MoveAside "${CAMERA64}"
  !insertmacro MoveAside "${CAMERA32}"
  ; A camera still in use is deleted at the next restart, but that is no reason
  ; to ask for one: the finish page keeps "Open SnapKam" instead.
  SetRebootFlag false
  File /r "${DIST}\*.*"

  !insertmacro CameraRegistration "" "" $0
  ${If} $0 != 0
    DetailPrint "The SnapKam camera could not be registered (regsvr32 returned $0)."
    MessageBox MB_ICONEXCLAMATION|MB_OK "The SnapKam camera could not be registered (error $0). SnapKam will still run, but other apps will not see its camera. Try installing again." /SD IDOK
  ${EndIf}

  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\SnapKam.lnk" "$INSTDIR\snapkam.exe"

  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "SnapKam"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "Publisher" "SnapKam"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\snapkam.exe"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKLM "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $1 $2 $3
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "EstimatedSize" $1
SectionEnd

Section /o "Desktop shortcut" SectionDesktop
  CreateShortcut "$DESKTOP\SnapKam.lnk" "$INSTDIR\snapkam.exe"
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SectionProgram} "SnapKam and the SnapKam camera."
  !insertmacro MUI_DESCRIPTION_TEXT ${SectionDesktop} "A SnapKam shortcut on the desktop."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  Call un.WaitForSnapKamClosed
  !insertmacro CameraRegistration "un." "/u" $0
  Delete "$SMPROGRAMS\SnapKam.lnk"
  Delete "$DESKTOP\SnapKam.lnk"
  DeleteRegKey HKLM "${UNINSTALL_KEY}"

  ; The whole folder goes only if it is SnapKam's own; otherwise only what
  ; the installer put there, in case it was installed into a shared folder.
  ${GetFileName} "$INSTDIR" $1
  ${If} $1 == "SnapKam"
  ${AndIf} ${FileExists} "$INSTDIR\snapkam.exe"
    RMDir /r "$INSTDIR"
  ${Else}
    Delete "$INSTDIR\snapkam.exe"
    Delete "$INSTDIR\${CAMERA64}"
    Delete "$INSTDIR\${CAMERA32}"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
  ${EndIf}

  ; What SnapKam downloaded and made for this user. Their own effects and
  ; settings stay.
  SetShellVarContext current
  MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "Also remove the Lens files SnapKam downloaded and your Lens catalog?" /SD IDNO IDNO keep
    RMDir /r "$LOCALAPPDATA\SnapKam\runtime"
    RMDir "$LOCALAPPDATA\SnapKam"
  keep:
SectionEnd
