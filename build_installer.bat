@echo off
setlocal EnableExtensions
title DeskPulse - build standalone EXE
cd /d "%~dp0"

echo.
echo ============================================
echo  DeskPulse: building portable EXE
echo ============================================
echo.

rem --- 1. Build Release DeskPulse.exe -----------------------------------------
set "DESKPULSE_NO_PAUSE=1"
call "%~dp0build_cmd.bat"
if errorlevel 1 (
  echo ERROR: application build failed.
  exit /b 1
)

set "APP_EXE="
if exist "%~dp0build\Release\DeskPulse.exe" set "APP_EXE=%~dp0build\Release\DeskPulse.exe"
if not defined APP_EXE if exist "%~dp0build\DeskPulse.exe" set "APP_EXE=%~dp0build\DeskPulse.exe"
if not defined APP_EXE (
  echo ERROR: DeskPulse.exe was not found after the build.
  exit /b 1
)

rem --- 2. Read the application version from CMakeLists.txt --------------------
set "APP_VERSION="
for /f "tokens=3" %%v in ('findstr /r /c:"^project(DeskPulse VERSION " "%~dp0CMakeLists.txt"') do set "APP_VERSION=%%v"
if not defined APP_VERSION set "APP_VERSION=1.2.2"
echo Application version: %APP_VERSION%

rem --- 3. Stage only the files that belong in the installed application -------
rem The MSVC runtime is statically linked (CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded),
rem so DeskPulse.exe is a single self-contained file: no CRT DLLs are staged.
set "STAGE=%~dp0build\installer-stage"
if exist "%STAGE%" rmdir /s /q "%STAGE%"
mkdir "%STAGE%"
if errorlevel 1 (
  echo ERROR: cannot create staging folder "%STAGE%".
  exit /b 1
)

copy /y "%APP_EXE%" "%STAGE%\DeskPulse.exe" >nul || goto :copy_fail
copy /y "%~dp0LICENSE" "%STAGE%\LICENSE.txt" >nul || goto :copy_fail
copy /y "%~dp0installer\THIRD-PARTY-NOTICES.txt" "%STAGE%\THIRD-PARTY-NOTICES.txt" >nul || goto :copy_fail

set "STAGE_COUNT="
for /f %%c in ('dir /b /a-d "%STAGE%" 2^>nul ^| find /c /v ""') do set "STAGE_COUNT=%%c"
if not "%STAGE_COUNT%"=="3" (
  echo ERROR: staging folder contains an unexpected number of files: %STAGE_COUNT% ^(expected 3^).
  goto :fail
)

rem --- 4. Publish the standalone single-file build to dist\DeskPulse.exe -------
if not exist "%~dp0dist" mkdir "%~dp0dist"
set "STANDALONE=%~dp0dist\DeskPulse.exe"
copy /y "%STAGE%\DeskPulse.exe" "%STANDALONE%" >nul || goto :copy_fail
for %%A in ("%STANDALONE%") do echo Standalone EXE size: %%~zA bytes

rem The portable publication set is only DeskPulse.exe. DeskPulse_Setup.exe is
rem optional and is NOT built or published by default.
set "WITH_INSTALLER=0"
if /i "%~1"=="--with-installer" set "WITH_INSTALLER=1"
if /i "%DESKPULSE_WITH_INSTALLER%"=="1" set "WITH_INSTALLER=1"

if "%WITH_INSTALLER%"=="0" (
  rem Do not leave an older optional installer next to the portable EXE.
  if exist "%~dp0dist\DeskPulse_Setup.exe" del /f /q "%~dp0dist\DeskPulse_Setup.exe"
  echo.
  echo SUCCESS! Portable EXE created:
  echo   %STANDALONE%
  echo Optional installer skipped ^(use build_installer.bat --with-installer only if needed^).
  echo.
  powershell -NoProfile -Command "$h=(Get-FileHash -Algorithm SHA256 -LiteralPath '%STANDALONE%').Hash; Write-Output ('SHA256 DeskPulse.exe: ' + $h)"
  exit /b 0
)

rem --- 5. Optional Inno Setup installer ---------------------------------------
set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" (
  echo ERROR: Inno Setup 6 was not found ^(ISCC.exe^).
  echo Install Inno Setup 6 and run this script again.
  exit /b 1
)
echo Inno Setup compiler: %ISCC%

set "OUT=%~dp0dist\DeskPulse_Setup.exe"
if exist "%OUT%" del /f /q "%OUT%"

"%ISCC%" /Qp "/DAppVersion=%APP_VERSION%" "%~dp0installer\DeskPulse.iss"
if errorlevel 1 (
  echo ERROR: Inno Setup compilation failed.
  exit /b 1
)
if not exist "%OUT%" (
  echo ERROR: DeskPulse_Setup.exe was not created.
  exit /b 1
)

for %%A in ("%OUT%") do echo Optional installer size: %%~zA bytes
echo.
echo SUCCESS! Standalone EXE created:
echo   %STANDALONE%
echo Optional installer created:
echo   %OUT%
echo.
powershell -NoProfile -Command "$h=(Get-FileHash -Algorithm SHA256 -LiteralPath '%STANDALONE%').Hash; Write-Output ('SHA256 DeskPulse.exe: ' + $h); $h2=(Get-FileHash -Algorithm SHA256 -LiteralPath '%OUT%').Hash; Write-Output ('SHA256 DeskPulse_Setup.exe: ' + $h2)"
exit /b 0

:copy_fail
echo ERROR: failed to copy files into the staging folder.
goto :fail

:fail
echo.
echo BUILD FAILED.
exit /b 1
