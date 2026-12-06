@echo off
setlocal
set "RECOVERY_ROOT=%~dp0.."
set "RECOVERY_OUT=%RECOVERY_ROOT%\build-clangcl\tests"
if not exist "%RECOVERY_OUT%" mkdir "%RECOVERY_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%RECOVERY_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%RECOVERY_ROOT%\project" /I"%RECOVERY_ROOT%\project\external\phnt" /I"%RECOVERY_ROOT%\vcpkg_installed\x64-windows-static\include" "%RECOVERY_ROOT%\tests\preview_recovery_test.cpp" "%RECOVERY_ROOT%\project\external\xdraw\xdraw.cpp" /Fe:preview_recovery_test.exe /link /LIBPATH:"%RECOVERY_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
preview_recovery_test.exe || exit /b 1
popd
