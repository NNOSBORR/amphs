@echo off
setlocal
set "POSTFX_ROOT=%~dp0.."
set "POSTFX_OUT=%POSTFX_ROOT%\build-clangcl\tests"
if not exist "%POSTFX_OUT%" mkdir "%POSTFX_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
python "%POSTFX_ROOT%\tests\generate_postfx_test.py" || exit /b 1
set "FXC="
for /d %%V in ("%ProgramFiles(x86)%\Windows Kits\10\bin\10.*") do (
    if exist "%%V\x64\fxc.exe" set "FXC=%%V\x64\fxc.exe"
)
if not defined FXC exit /b 1
"%FXC%" /nologo /T ps_4_0 /E main /Fh "%POSTFX_OUT%\postfx_rays_original.inc" /Vn g_original_rays "%POSTFX_ROOT%\tests\postfx_rays_original.hlsl" || exit /b 1
pushd "%POSTFX_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%POSTFX_ROOT%\project" /I"%POSTFX_OUT%" /I"%POSTFX_ROOT%\project\external\phnt" /I"%POSTFX_ROOT%\vcpkg_installed\x64-windows-static\include" "%POSTFX_ROOT%\tests\postfx_render_test.cpp" /Fe:postfx_render_test.exe /link /LIBPATH:"%POSTFX_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
:: .\ explicito: NoDefaultCurrentDirectoryInExePath faz o cmd nao achar o exe.
".\postfx_render_test.exe" || (popd & exit /b 1)
popd
