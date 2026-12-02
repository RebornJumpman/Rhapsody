@echo off
setlocal
rem Copy this script to a writable folder shared with the Windows 2000 VM.
set "RHAPSODY_BASELINE=%~dp0win2000-sp4"
if not exist "%RHAPSODY_BASELINE%\." mkdir "%RHAPSODY_BASELINE%"
if not exist "%RHAPSODY_BASELINE%\." goto failed
ver > "%RHAPSODY_BASELINE%\version.txt"
for %%D in (kernel32 user32 gdi32 comctl32 msvcrt ntdll) do (
    copy /y "%SystemRoot%\System32\%%D.dll" "%RHAPSODY_BASELINE%\%%D.dll" >nul
    if errorlevel 1 goto failed
)
echo Copied the Windows DLLs to "%RHAPSODY_BASELINE%".
echo Keep these files local and return the folder path to the developer.
pause
exit /b 0

:failed
echo Could not create the baseline folder or copy a required DLL.
pause
exit /b 1
