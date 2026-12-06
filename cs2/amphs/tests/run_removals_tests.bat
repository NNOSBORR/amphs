@echo off
setlocal
set "REM_ROOT=%~dp0.."
set "REM_OUT=%REM_ROOT%\build-clangcl\removals-tests"
set "REM_EXE=removals_test.exe"
if "%~1"=="--before" set "REM_EXE=removals_before.exe"
for /f "usebackq delims=" %%P in ("%REM_ROOT%\..\..\..\graphify-out\.graphify_python") do set "REM_PYTHON=%%P"
"%REM_PYTHON%" "%~dp0generate_removals_test.py" %* || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%REM_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /D_CRT_SECURE_NO_WARNINGS /I"%REM_OUT%" /I"%REM_ROOT%\project" "%REM_ROOT%\tests\removals_test.cpp" /Fe:%REM_EXE% || exit /b 1
%REM_EXE%
set "REM_RESULT=%ERRORLEVEL%"
popd
exit /b %REM_RESULT%
