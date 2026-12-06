@echo off
setlocal
set "HZ_ROOT=%~dp0.."
set "HZ_OUT=%HZ_ROOT%\build-clangcl\tests"
if not exist "%HZ_OUT%" mkdir "%HZ_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%HZ_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%HZ_ROOT%\project" /I"%HZ_ROOT%\project\external\phnt" /I"%HZ_ROOT%\vcpkg_installed\x64-windows-static\include" "%HZ_ROOT%\tests\humanizer_test.cpp" "%HZ_ROOT%\project\core\features\combat\humanize\humanizer.cpp" "%HZ_ROOT%\project\external\xdraw\xdraw.cpp" "%HZ_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:humanizer_test.exe /link /LIBPATH:"%HZ_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
humanizer_test.exe || exit /b 1
popd
