@echo off
:: Teste WARP da profundidade da cena (postfx_depth.cpp de producao incluido como
:: texto) + snow cover / puddles / debug. Usa os .inc ja gerados por
:: project\core\features\world\impl\postfx\build_shaders.bat.
setlocal
set "POSTFX_ROOT=%~dp0.."
set "POSTFX_OUT=%POSTFX_ROOT%\build-clangcl\tests"
if not exist "%POSTFX_OUT%" mkdir "%POSTFX_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
pushd "%POSTFX_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /D_CRT_SECURE_NO_WARNINGS -Wno-everything /I"%POSTFX_ROOT%\project" /I"%POSTFX_ROOT%\project\external\phnt" /I"%POSTFX_ROOT%\vcpkg_installed\x64-windows-static\include" "%POSTFX_ROOT%\tests\postfx_depth_test.cpp" /Fe:postfx_depth_test.exe /link d3d11.lib dxgi.lib d3dcompiler.lib user32.lib gdi32.lib ole32.lib uuid.lib || (popd & exit /b 1)
:: .\ explicito: NoDefaultCurrentDirectoryInExePath faz o cmd nao achar o exe.
".\postfx_depth_test.exe"
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
