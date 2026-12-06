@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
for /f "usebackq delims=" %%P in ("%~dp0..\..\..\..\graphify-out\.graphify_python") do set "RECORDER_PYTHON=%%P"
"%RECORDER_PYTHON%" "%~dp0run_movement_recorder_tests.py" --out "%~dp0..\build-clangcl\movement-recorder-tests" || exit /b 1
