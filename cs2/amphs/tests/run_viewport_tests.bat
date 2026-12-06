@echo off
setlocal
set "TEST_ROOT=%~dp0.."
set "TEST_OUT=%TEST_ROOT%\build-clangcl\tests"
if not exist "%TEST_OUT%" mkdir "%TEST_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "TEST_CLANG=C:\Program Files\LLVM\bin\clang-cl.exe"
pushd "%TEST_OUT%"
"%TEST_CLANG%" /nologo /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%TEST_ROOT%\project" /I"%TEST_ROOT%\project\external\phnt" /I"%TEST_ROOT%\vcpkg_installed\x64-windows-static\include" "%TEST_ROOT%\tests\viewport_render_test.cpp" "%TEST_ROOT%\project\external\xdraw\xdraw.cpp" /Fe:viewport_render_test.exe /link /LIBPATH:"%TEST_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
viewport_render_test.exe || exit /b 1
for %%T in (player_bounds_test item_overlay_test) do (
  "%TEST_CLANG%" /nologo /std:c++latest /EHsc /O2 /MT "%TEST_ROOT%\tests\%%T.cpp" /Fe:%%T.exe || exit /b 1
  %%T.exe || exit /b 1
)
popd
