@echo off
setlocal
set "STYLE_ROOT=%~dp0.."
set "STYLE_OUT=%STYLE_ROOT%\build-clangcl\tests"
if not exist "%STYLE_OUT%" mkdir "%STYLE_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "STYLE_CLANG=C:\Program Files\LLVM\bin\clang-cl.exe"
pushd "%STYLE_OUT%"
"%STYLE_CLANG%" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%STYLE_ROOT%\project" /I"%STYLE_ROOT%\project\external\phnt" /I"%STYLE_ROOT%\vcpkg_installed\x64-windows-static\include" "%STYLE_ROOT%\tests\visual_style_preview.cpp" "%STYLE_ROOT%\project\external\xdraw\xdraw.cpp" /Fe:visual_style_preview.exe /link /LIBPATH:"%STYLE_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
visual_style_preview.exe || exit /b 1
"%STYLE_CLANG%" /nologo /std:c++20 /EHsc /O2 /MT "%STYLE_ROOT%\tests\fire_contour_test.cpp" /Fe:fire_contour_test.exe || exit /b 1
fire_contour_test.exe || exit /b 1
popd
