@echo off
setlocal
set "CHECKBOX_ROOT=%~dp0.."
set "CHECKBOX_OUT=%CHECKBOX_ROOT%\build-clangcl\tests"
if not exist "%CHECKBOX_OUT%" mkdir "%CHECKBOX_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%CHECKBOX_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%CHECKBOX_ROOT%\project" /I"%CHECKBOX_ROOT%\project\external\phnt" /I"%CHECKBOX_ROOT%\vcpkg_installed\x64-windows-static\include" "%CHECKBOX_ROOT%\tests\checkbox_interaction_test.cpp" "%CHECKBOX_ROOT%\project\external\xdraw\xdraw.cpp" "%CHECKBOX_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:checkbox_interaction_test.exe /link /LIBPATH:"%CHECKBOX_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
checkbox_interaction_test.exe || exit /b 1
popd
