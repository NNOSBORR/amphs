@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
for /f "usebackq delims=" %%P in ("%~dp0..\..\..\..\graphify-out\.graphify_python") do set "BIND_CAPTURE_PYTHON=%%P"
"%BIND_CAPTURE_PYTHON%" "%~dp0run_bind_capture_tests.py" || exit /b 1
