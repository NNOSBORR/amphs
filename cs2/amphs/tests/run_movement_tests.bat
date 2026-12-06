@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
for /f "usebackq delims=" %%P in ("%~dp0..\..\..\..\graphify-out\.graphify_python") do set "MOVEMENT_PYTHON=%%P"
"%MOVEMENT_PYTHON%" "%~dp0run_movement_tests.py" --out "%~dp0..\build-clangcl\movement-tests" || exit /b 1
