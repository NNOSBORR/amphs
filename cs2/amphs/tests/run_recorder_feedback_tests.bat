@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
"C:\Users\mahir\AppData\Roaming\uv\tools\graphifyy\Scripts\python.exe" "%~dp0run_recorder_feedback_tests.py" || exit /b 1
