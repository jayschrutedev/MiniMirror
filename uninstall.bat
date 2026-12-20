@echo off
rem Mini Mirror - uninstall
tasklist /fi "imagename eq obs64.exe" | find /i "obs64.exe" >nul
if not errorlevel 1 (
  echo Please close OBS first.
  pause
  exit /b 1
)
set "DST=%ProgramData%\obs-studio\plugins\mini-mirror"
if exist "%DST%" rmdir /s /q "%DST%"
echo Mini Mirror removed.
echo Existing Mini Mirror sources in your scenes stay as empty sources.
pause
