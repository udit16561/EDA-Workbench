; Per-user setup of the EDA Workbench (v1.4a), built with NSIS (zlib/libpng licence) by
; scripts/make_installer.ps1. No administrator rights: files go to %LOCALAPPDATA%\Programs, the
; "Installed apps" entry to HKEY_CURRENT_USER. Silent: /S, and /D=<folder> as the last option.
; Exit codes: 0 done, 2 the folder has other files, 3 the app is running, 4 installed elsewhere,
; 5 files could not be written or removed.
; The uninstaller deletes only the files this setup wrote (FILE_LIST), the AI pack and the system
; check report. Projects, settings, logs and any other file stay.

Unicode true
!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"

; given by make_installer.ps1: APP_ID APP_NAME VERSION VERSION4 SOURCE OUTFILE FILE_LIST SIZE_KB
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}"
!define MARKER "${APP_ID}.install"

Name "${APP_NAME}"
OutFile "${OUTFILE}"
RequestExecutionLevel user
SetCompressor /FINAL zlib   ; the only compression module under the zlib licence alone (docs/DEPENDENCIES.md)
InstallDir "$LOCALAPPDATA\Programs\${APP_NAME}"
InstallDirRegKey HKCU "${UNINST_KEY}" "InstallLocation"
BrandingText "${APP_NAME} ${VERSION}"

VIProductVersion "${VERSION4}"
VIAddVersionKey "ProductName" "${APP_NAME}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "${APP_NAME} setup"
VIAddVersionKey "LegalCopyright" "MIT licence"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "This installs ${APP_NAME} ${VERSION} for you only. No administrator rights are needed.$\r$\n$\r$\nClose the app before you continue."
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE LeaveDirectory
!define MUI_FINISHPAGE_RUN "$INSTDIR\EDAWorkbench.exe"
!define MUI_UNCONFIRMPAGE_TEXT_TOP "Removes the app and the AI pack. Your projects, your own files, and the settings, logs and downloaded assistant in %LOCALAPPDATA%\EDA Workbench stay."

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; A program that runs cannot be opened for writing. $0 = 1 when the app in $INSTDIR runs.
!macro APP_RUNNING_FUNCTION un
Function ${un}AppRunning
    StrCpy $0 0
    IfFileExists "$INSTDIR\EDAWorkbench.exe" 0 done
    ClearErrors
    FileOpen $1 "$INSTDIR\EDAWorkbench.exe" a
    IfErrors 0 +3
    StrCpy $0 1
    Goto done
    FileClose $1
    done:
FunctionEnd
!macroend
!insertmacro APP_RUNNING_FUNCTION ""
!insertmacro APP_RUNNING_FUNCTION "un."

; $R0 = 0 when $INSTDIR may be installed into, else the exit code, with the reason in $R1.
Function CheckTarget
    StrCpy $R0 0
    ReadRegStr $2 HKCU "${UNINST_KEY}" "InstallLocation"
    StrCmp $2 "" folder
    StrCmp $2 $INSTDIR folder
    IfFileExists "$2\${MARKER}" 0 folder
    StrCpy $R0 4
    StrCpy $R1 "${APP_NAME} is already installed in $2. Install there, or uninstall it first."
    Return
    folder:
    IfFileExists "$INSTDIR\${MARKER}" running
    ${DirState} "$INSTDIR" $3
    StrCmp $3 1 0 running
    StrCpy $R0 2
    StrCpy $R1 "The folder $INSTDIR already has other files in it. Choose an empty or new folder."
    Return
    running:
    Call AppRunning
    StrCmp $0 1 0 +3
    StrCpy $R0 3
    StrCpy $R1 "${APP_NAME} is running. Close it first."
FunctionEnd

Function LeaveDirectory
    Call CheckTarget
    StrCmp $R0 0 +3
    MessageBox MB_ICONEXCLAMATION "$R1"
    Abort
FunctionEnd

!macro FAIL code text
    SetErrorLevel ${code}
    DetailPrint "${text}"
    MessageBox MB_ICONSTOP "${text}" /SD IDOK
    Abort
!macroend

Section "Install"
    Call CheckTarget
    StrCmp $R0 0 checked
    SetErrorLevel $R0
    DetailPrint "$R1"
    MessageBox MB_ICONSTOP "$R1" /SD IDOK
    Abort
    checked:
    ; an upgrade first removes the files of the installed version (its own uninstaller knows them)
    IfFileExists "$INSTDIR\${MARKER}" 0 copy
    IfFileExists "$INSTDIR\Uninstall.exe" 0 copy
    ClearErrors
    ExecWait '"$INSTDIR\Uninstall.exe" /S /UPGRADE _?=$INSTDIR' $4
    ${If} ${Errors}
    ${OrIf} $4 <> 0
        !insertmacro FAIL 5 "The installed version could not be removed."
    ${EndIf}
    copy:
    SetOutPath "$INSTDIR"
    ; the marker and the uninstaller first: a setup that is cut off can then be run again or removed
    FileOpen $1 "$INSTDIR\${MARKER}" w
    FileWrite $1 "${VERSION}"
    FileClose $1
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    WriteRegStr HKCU "${UNINST_KEY}" "DisplayName" "${APP_NAME}"
    WriteRegStr HKCU "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\EDAWorkbench.exe"
    WriteRegStr HKCU "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKCU "${UNINST_KEY}" "EstimatedSize" ${SIZE_KB}
    WriteRegDWORD HKCU "${UNINST_KEY}" "NoModify" 1
    WriteRegDWORD HKCU "${UNINST_KEY}" "NoRepair" 1
    ClearErrors
    File /r "${SOURCE}\*.*"
    ${If} ${Errors}
        !insertmacro FAIL 5 "Some files could not be written. Check the free disk space and run the setup again."
    ${EndIf}
    CreateShortcut "$SMPROGRAMS\${APP_NAME}.lnk" "$INSTDIR\EDAWorkbench.exe"
SectionEnd

Section "Uninstall"
    Call un.AppRunning
    ${If} $0 = 1
        !insertmacro FAIL 3 "${APP_NAME} is running. Close it first."
    ${EndIf}
    ${IfNot} ${FileExists} "$INSTDIR\${MARKER}"
        !insertmacro FAIL 5 "This is not the folder ${APP_NAME} was installed in."
    ${EndIf}
    ClearErrors
    Delete "$INSTDIR\EDAWorkbench.exe"
    ${If} ${Errors}
        !insertmacro FAIL 5 "EDAWorkbench.exe could not be removed."
    ${EndIf}
    !include "${FILE_LIST}"
    ${GetParameters} $1
    ClearErrors
    ${GetOptions} $1 "/UPGRADE" $2
    IfErrors 0 done   ; an upgrade keeps the AI pack, the shortcut and the entry
    ; the AI pack, which the user unzips into the app folder
    ${If} ${FileExists} "$INSTDIR\aipack\python\python.exe"
        RMDir /r "$INSTDIR\aipack"
    ${EndIf}
    Delete "$INSTDIR\eda-system-check.txt"
    Delete "$SMPROGRAMS\${APP_NAME}.lnk"
    DeleteRegKey HKCU "${UNINST_KEY}"
    Delete "$INSTDIR\${MARKER}"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"   ; only when empty
    done:
SectionEnd
