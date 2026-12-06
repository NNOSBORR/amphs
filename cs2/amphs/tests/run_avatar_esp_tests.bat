@echo off
setlocal
set "AVATAR_ROOT=%~dp0.."
set "AVATAR_OUT=%AVATAR_ROOT%\build-clangcl\avatar-tests"
if not exist "%AVATAR_OUT%" mkdir "%AVATAR_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%AVATAR_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%AVATAR_ROOT%\project" /I"%AVATAR_ROOT%\project\external\phnt" /I"%AVATAR_ROOT%\vcpkg_installed\x64-windows-static\include" "%AVATAR_ROOT%\tests\avatar_esp_test.cpp" "%AVATAR_ROOT%\project\external\xdraw\xdraw.cpp" "%AVATAR_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:avatar_esp_test.exe /link /LIBPATH:"%AVATAR_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
avatar_esp_test.exe || exit /b 1
popd
