@echo off
setlocal enabledelayedexpansion

if not defined VSCMD_ARG_TGT_ARCH (
  set "VS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
  if not exist "!VS!" for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do set "VS=%%i\VC\Auxiliary\Build\vcvars64.bat"
  if not exist "!VS!" echo [!] vcvars64.bat nao encontrado & exit /b 1
  call "!VS!" >nul
)

cd /d "%~dp0"
if not exist bin mkdir bin

cl /nologo /std:c++17 /EHsc /O2 /MT /W3 /DNOMINMAX /DWIN32_LEAN_AND_MEAN ^
   /Fobin\ /Febin\skyrender.exe skyrender.cpp
if errorlevel 1 (echo. & echo [!] BUILD FALHOU & exit /b 1)

echo.
echo [+] bin\skyrender.exe
