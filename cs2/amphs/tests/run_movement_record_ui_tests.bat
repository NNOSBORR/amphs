@echo off
setlocal
set "RECORD_ROOT=%~dp0.."
set "RECORD_OUT=%RECORD_ROOT%\build-clangcl\movement-record-ui"
if not exist "%RECORD_OUT%" mkdir "%RECORD_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
for /f "usebackq delims=" %%P in ("%RECORD_ROOT%\..\..\..\graphify-out\.graphify_python") do set "RECORD_PYTHON=%%P"
"%RECORD_PYTHON%" "%~dp0generate_movement_record_ui_test.py" || exit /b 1
pushd "%RECORD_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%RECORD_OUT%" /I"%RECORD_ROOT%\project" /I"%RECORD_ROOT%\project\external\phnt" /I"%RECORD_ROOT%\vcpkg_installed\x64-windows-static\include" "%RECORD_ROOT%\tests\movement_record_ui_test.cpp" "%RECORD_ROOT%\project\external\xdraw\xdraw.cpp" "%RECORD_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:movement_record_ui_test.exe /link /LIBPATH:"%RECORD_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
movement_record_ui_test.exe %* || exit /b 1
if "%~1"=="" (
    movement_record_ui_test.exe --popup-scroll-only || exit /b 1
)
popd
