@echo off
setlocal
set "SLIDER_ROOT=%~dp0.."
set "SLIDER_OUT=%SLIDER_ROOT%\build-clangcl\tests"
if not exist "%SLIDER_OUT%" mkdir "%SLIDER_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%SLIDER_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%SLIDER_ROOT%\project" /I"%SLIDER_ROOT%\project\external\phnt" /I"%SLIDER_ROOT%\vcpkg_installed\x64-windows-static\include" "%SLIDER_ROOT%\tests\slider_interaction_test.cpp" "%SLIDER_ROOT%\project\external\xdraw\xdraw.cpp" "%SLIDER_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:slider_interaction_test.exe /link /LIBPATH:"%SLIDER_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
slider_interaction_test.exe || exit /b 1
popd
