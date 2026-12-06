@echo off
setlocal
set "MEDIA_ROOT=%~dp0.."
set "MEDIA_OUT=%MEDIA_ROOT%\build-clangcl\tests"
if not exist "%MEDIA_OUT%" mkdir "%MEDIA_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%MEDIA_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /I"%MEDIA_ROOT%\project" /I"%MEDIA_ROOT%\build-clangcl\generated" "%MEDIA_ROOT%\tests\media_bridge_test.cpp" /Fe:media_bridge_test.exe /link windowsapp.lib || exit /b 1
media_bridge_test.exe || exit /b 1
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%MEDIA_ROOT%\project" /I"%MEDIA_ROOT%\project\external\phnt" /I"%MEDIA_ROOT%\vcpkg_installed\x64-windows-static\include" "%MEDIA_ROOT%\tests\music_card_test.cpp" "%MEDIA_ROOT%\project\external\xdraw\xdraw.cpp" "%MEDIA_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:music_card_test.exe /link /LIBPATH:"%MEDIA_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
music_card_test.exe || exit /b 1
popd
