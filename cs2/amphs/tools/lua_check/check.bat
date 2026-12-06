@echo off
rem Syntax-check de UM .cpp/.c com os flags da DLL (ou do preview com "preview" no 2o arg).
rem Nao gera nada no disco: seguro de rodar em paralelo, nao disputa o ninja.
rem   tools\lua_check\check.bat project\core\lua\impl\engine.cpp
rem   tools\lua_check\check.bat preview\preview_lua_game.cpp preview
setlocal
set "ROOT=%~dp0..\.."
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
set "DEFS=-DNDEBUG -DUNICODE -D_UNICODE -D_CRT_SECURE_NO_WARNINGS -D_WINDOWS -DWIN32"
if /I "%~2"=="preview" (set "DEFS=%DEFS% -DAMPHS_PREVIEW") else (set "DEFS=%DEFS% -DAMPHSCS2_EXPORTS -D_USRDLL -Dcs2_EXPORTS")
set "INC=-I%ROOT%\build-clangcl\generated -I%ROOT%\project\external\phnt -I%ROOT%\project -I%ROOT%\preview -I%ROOT%\vcpkg_installed\x64-windows-static\include"
set "EXT=%~x1"
if /I "%EXT%"==".c" (
  "C:\Program Files\LLVM\bin\clang-cl.exe" /Zs /TC -MT /W1 -Wno-unused-local-typedef %DEFS% %INC% "%~1"
) else (
  "C:\Program Files\LLVM\bin\clang-cl.exe" /Zs /EHsc -clang:-std=c++23 -MT /W1 /arch:AVX2 /Zc:threadSafeInit- %DEFS% %INC% "%~1"
)
exit /b %ERRORLEVEL%
