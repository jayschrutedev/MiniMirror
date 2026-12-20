@echo off
rem Mini Mirror - install (copies the plugin into the OBS plugin folder for all users)
cd /d "%~dp0"
tasklist /fi "imagename eq obs64.exe" | find /i "obs64.exe" >nul
if not errorlevel 1 (
  echo Please close OBS first.
  pause
  exit /b 1
)
set "SRC=%~dp0mini-mirror"
if not exist "%SRC%\mini-mirror.dll" set "SRC=%~dp0dist\MiniMirror-0.9.0-beta-win64\mini-mirror"
if not exist "%SRC%\mini-mirror.dll" (
  echo mini-mirror.dll not found.
  pause
  exit /b 1
)
set "DST=%ProgramData%\obs-studio\plugins\mini-mirror"
rem OBS 33+ plugin layout: plugins\mini-mirror\mini-mirror.dll + data\  (the old bin\64bit layout is "legacy")
if exist "%DST%\bin" rmdir /s /q "%DST%\bin"
if not exist "%DST%" mkdir "%DST%"
if not exist "%DST%\data\locale" mkdir "%DST%\data\locale"
copy /y "%SRC%\mini-mirror.dll" "%DST%\" >nul || goto :err
copy /y "%SRC%\data\locale\*.ini" "%DST%\data\locale\" >nul || goto :err
echo.
echo Mini Mirror installed.
echo Start OBS: Sources ^> + ^> "Mini Mirror (Meta Link)"
pause
exit /b 0
:err
echo Copy failed. Try running install.bat as administrator.
pause
exit /b 1
