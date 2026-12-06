@echo off
setlocal
set "CAMERA_ROOT=%~dp0.."
set "CAMERA_OUT=%CAMERA_ROOT%\build-clangcl\camera-tests"
if not exist "%CAMERA_OUT%" mkdir "%CAMERA_OUT%"
for /f "usebackq delims=" %%P in ("%CAMERA_ROOT%\..\..\..\graphify-out\.graphify_python") do set "CAMERA_PYTHON=%%P"
"%CAMERA_PYTHON%" "%~dp0generate_camera_controls_test.py" "%CAMERA_OUT%\camera_controls_test.cpp" || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%CAMERA_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /O2 /MT camera_controls_test.cpp /Fe:camera_controls_test.exe || exit /b 1
camera_controls_test.exe || exit /b 1
popd
