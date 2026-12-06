@echo off
setlocal
set "INVENTORY_ROOT=%~dp0.."
set "INVENTORY_OUT=%INVENTORY_ROOT%\build-clangcl\tests"
if not exist "%INVENTORY_OUT%" mkdir "%INVENTORY_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%INVENTORY_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%INVENTORY_ROOT%\project" /I"%INVENTORY_ROOT%\project\external\phnt" /I"%INVENTORY_ROOT%\vcpkg_installed\x64-windows-static\include" "%INVENTORY_ROOT%\tests\inventory_sync_test.cpp" "%INVENTORY_ROOT%\project\external\xdraw\xdraw.cpp" "%INVENTORY_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:inventory_sync_test.exe /link /LIBPATH:"%INVENTORY_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
inventory_sync_test.exe || exit /b 1
popd


