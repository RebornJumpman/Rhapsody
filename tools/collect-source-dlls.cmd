@echo off
setlocal
set "RHAPSODY_BASELINE=%~dp0win2000-sp4"
if not exist "%RHAPSODY_BASELINE%\." mkdir "%RHAPSODY_BASELINE%"
if not exist "%RHAPSODY_BASELINE%\." goto failed
ver > "%RHAPSODY_BASELINE%\version.txt"
for %%D in (comdlg32 advapi32 imm32) do (
    copy /y "%SystemRoot%\System32\%%D.dll" "%RHAPSODY_BASELINE%\%%D.dll" >nul
    if errorlevel 1 goto failed
)
echo Copied the Source editor DLLs to "%RHAPSODY_BASELINE%".
pause
exit /b 0

:failed
echo Could not create the baseline folder or copy a required DLL.
pause
exit /b 1
