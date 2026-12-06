@echo off
setlocal
set "SYNC_ROOT=%~dp0.."
set "SYNC_OUT=%SYNC_ROOT%\build-clangcl\tests"
if not exist "%SYNC_OUT%" mkdir "%SYNC_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%SYNC_ROOT%\tests\generate_sync_native_test.py" || exit /b 1
pushd "%SYNC_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%SYNC_ROOT%\project" /I"%SYNC_ROOT%\project\external\phnt" /I"%SYNC_ROOT%\vcpkg_installed\x64-windows-static\include" "%SYNC_ROOT%\tests\synchronization_protocol_test.cpp" "%SYNC_ROOT%\project\external\xdraw\xdraw.cpp" "%SYNC_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:synchronization_protocol_test.exe /link /LIBPATH:"%SYNC_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
synchronization_protocol_test.exe || exit /b 1
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /I"%SYNC_OUT%" /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%SYNC_ROOT%\project" /I"%SYNC_ROOT%\project\external\phnt" /I"%SYNC_ROOT%\vcpkg_installed\x64-windows-static\include" "%SYNC_ROOT%\tests\sync_native_test.cpp" "%SYNC_ROOT%\project\external\xdraw\xdraw.cpp" "%SYNC_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:sync_native_test.exe /link /LIBPATH:"%SYNC_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
sync_native_test.exe || exit /b 1
popd


