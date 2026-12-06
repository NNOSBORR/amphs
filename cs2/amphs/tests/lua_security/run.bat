@echo off
rem Compila e roda o harness das regras de seguranca da API Lua (sem jogo).
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%TEMP%\amphs_lua_security"
if not exist "%OUT%" mkdir "%OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /EHsc -clang:-std=c++23 /O1 -I"%ROOT%\project" "%~dp0policy_test.cpp" "%ROOT%\project\core\lua\impl\policy.cpp" /Fo"%OUT%\\" /Fe"%OUT%\policy_test.exe" || exit /b 1
"%OUT%\policy_test.exe"
exit /b %ERRORLEVEL%
