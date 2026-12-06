@echo off
setlocal
set "ACC_ROOT=%~dp0.."
set "ACC_OUT=%ACC_ROOT%\build-clangcl\local-accessories-tests"
if not exist "%ACC_OUT%" mkdir "%ACC_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
python "%~dp0generate_local_accessories_test.py" || exit /b 1
pushd "%ACC_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%ACC_OUT%" /I"%ACC_ROOT%\project" /I"%ACC_ROOT%\project\external\phnt" /I"%ACC_ROOT%\vcpkg_installed\x64-windows-static\include" "%ACC_ROOT%\tests\local_accessories_test.cpp" "%ACC_ROOT%\project\external\xdraw\xdraw.cpp" "%ACC_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:local_accessories_test.exe /link /LIBPATH:"%ACC_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
local_accessories_test.exe
set "ACC_EXIT=%ERRORLEVEL%"
popd
exit /b %ACC_EXIT%
