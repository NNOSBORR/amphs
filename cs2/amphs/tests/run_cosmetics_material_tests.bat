@echo off
setlocal
set "COSMETICS_ROOT=%~dp0.."
set "COSMETICS_OUT=%COSMETICS_ROOT%\build-clangcl\tests"
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%COSMETICS_ROOT%\tests\generate_cosmetics_test.py" %* || exit /b 1
if not exist "%COSMETICS_OUT%" mkdir "%COSMETICS_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%COSMETICS_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%COSMETICS_OUT%" /I"%COSMETICS_ROOT%\project" /I"%COSMETICS_ROOT%\project\external\phnt" /I"%COSMETICS_ROOT%\vcpkg_installed\x64-windows-static\include" "%COSMETICS_ROOT%\tests\cosmetics_material_test.cpp" "%COSMETICS_ROOT%\project\external\xdraw\xdraw.cpp" "%COSMETICS_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:cosmetics_material_test.exe /link /OPT:REF /LIBPATH:"%COSMETICS_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
cosmetics_material_test.exe || exit /b 1
popd



