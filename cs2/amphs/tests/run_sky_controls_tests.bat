@echo off
setlocal
set "SKY_ROOT=%~dp0.."
set "SKY_OUT=%SKY_ROOT%\build-clangcl\sky-tests"
set "SKY_TEST_EXE=sky_controls_test.exe"
if "%~1"=="--before" set "SKY_TEST_EXE=sky_controls_before.exe"
if not exist "%SKY_OUT%" mkdir "%SKY_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
for /f "usebackq delims=" %%P in ("%SKY_ROOT%\..\..\..\graphify-out\.graphify_python") do set "SKY_PYTHON=%%P"
"%SKY_PYTHON%" "%~dp0generate_sky_controls_test.py" %* || exit /b 1
pushd "%SKY_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT "%SKY_ROOT%\tests\sky_camera_test.cpp" /Fe:sky_camera_test.exe || exit /b 1
sky_camera_test.exe || exit /b 1
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /w /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%SKY_OUT%" /I"%SKY_ROOT%\project" /I"%SKY_ROOT%\project\external\phnt" /I"%SKY_ROOT%\vcpkg_installed\x64-windows-static\include" "%SKY_ROOT%\tests\sky_controls_test.cpp" "%SKY_ROOT%\project\external\xdraw\xdraw.cpp" "%SKY_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:%SKY_TEST_EXE% /link /LIBPATH:"%SKY_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
%SKY_TEST_EXE% || exit /b 1
"%SKY_PYTHON%" "%~dp0generate_sky_controls_test.py" --render || exit /b 1
"%SKY_PYTHON%" "%~dp0generate_sky_controls_test.py" --render --weather || exit /b 1
popd
