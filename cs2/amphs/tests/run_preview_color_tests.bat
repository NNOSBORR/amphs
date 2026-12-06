@echo off
setlocal
set "PREVIEW_COLOR_ROOT=%~dp0.."
set "PREVIEW_COLOR_OUT=%PREVIEW_COLOR_ROOT%\build-clangcl\tests"
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%PREVIEW_COLOR_ROOT%\tests\generate_preview_request_test.py" || exit /b 1
if not exist "%PREVIEW_COLOR_OUT%" mkdir "%PREVIEW_COLOR_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%PREVIEW_COLOR_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%PREVIEW_COLOR_OUT%" /I"%PREVIEW_COLOR_ROOT%\project" /I"%PREVIEW_COLOR_ROOT%\project\external\phnt" /I"%PREVIEW_COLOR_ROOT%\vcpkg_installed\x64-windows-static\include" "%PREVIEW_COLOR_ROOT%\tests\preview_color_request_test.cpp" "%PREVIEW_COLOR_ROOT%\project\external\xdraw\xdraw.cpp" "%PREVIEW_COLOR_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:preview_color_request_test.exe /link /OPT:REF /LIBPATH:"%PREVIEW_COLOR_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
preview_color_request_test.exe || exit /b 1
popd



