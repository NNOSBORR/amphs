@echo off
:: Teste offline do shader sky (packs embutidos): compila como o runtime,
:: renderiza cada ceu em PPM, mede GPU ms em 1080p e confere o modo cubemap.
:: Uso: run_sky_shader_tests.bat [pasta de saida] [warp]
setlocal
set "SKY_ROOT=%~dp0.."
set "SKY_OUT=%SKY_ROOT%\build-clangcl\tests"
if not exist "%SKY_OUT%" mkdir "%SKY_OUT%"
set "SKY_IMG=%~1"
if "%SKY_IMG%"=="" set "SKY_IMG=%SKY_OUT%\sky_shader"
if not exist "%SKY_IMG%" mkdir "%SKY_IMG%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
pushd "%SKY_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT -Wno-everything "%SKY_ROOT%\tests\sky_shader_render_test.cpp" /Fe:sky_shader_render_test.exe /link d3d11.lib d3dcompiler.lib || (popd & exit /b 1)
".\sky_shader_render_test.exe" "%SKY_IMG%" %2 %3
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
