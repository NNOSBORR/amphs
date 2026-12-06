@echo off
setlocal
set "ATTACHMENT_ROOT=%~dp0.."
set "ATTACHMENT_OUT=%ATTACHMENT_ROOT%\build-clangcl\inventory-popup-tests"
if not exist "%ATTACHMENT_OUT%" mkdir "%ATTACHMENT_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%ATTACHMENT_ROOT%\tests\generate_inventory_popup_test.py" || exit /b 1
pushd "%ATTACHMENT_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%ATTACHMENT_OUT%" /I"%ATTACHMENT_ROOT%\project" /I"%ATTACHMENT_ROOT%\project\external\phnt" /I"%ATTACHMENT_ROOT%\vcpkg_installed\x64-windows-static\include" "%ATTACHMENT_ROOT%\tests\inventory_popup_test.cpp" "%ATTACHMENT_ROOT%\project\external\xdraw\xdraw.cpp" "%ATTACHMENT_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:inventory_popup_test.exe /link /LIBPATH:"%ATTACHMENT_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
inventory_popup_test.exe || exit /b 1
popd

