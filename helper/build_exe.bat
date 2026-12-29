@echo off
rem Builds dist\ClaudeDeck\ClaudeDeck.exe (and the installer, if Inno Setup 6 is installed).
rem Needs Python 3.11+ from python.org. Run from this folder.
setlocal
cd /d "%~dp0"
if not exist .venv (
  py -3 -m venv .venv || python -m venv .venv || goto :fail
)
call .venv\Scripts\activate.bat || goto :fail
python -m pip install --upgrade pip >nul
python -m pip install -r requirements.txt "pyinstaller>=6.6" || goto :fail
for /f %%v in ('python set_version.py') do set VER=%%v
if "%VER%"=="" goto :fail
pyinstaller --noconfirm --clean ClaudeDeck.spec || goto :fail
echo.
echo Checking the build...
start "" /wait dist\ClaudeDeck\ClaudeDeck.exe --selftest
type "%APPDATA%\ClaudeDeck\selftest.txt"
set ISCC="%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if exist %ISCC% (
  %ISCC% /DAppVersion=%VER% ..\installer\ClaudeDeck.iss || goto :fail
  echo Installer: ..\installer\Output\ClaudeDeck-Setup.exe
) else (
  echo Inno Setup 6 not found - skipped the installer. The app is in dist\ClaudeDeck\
)
echo Done.
pause
exit /b 0
:fail
echo Build failed.
pause
exit /b 1
