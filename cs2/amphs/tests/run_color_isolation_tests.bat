@echo off
setlocal
set "ISOLATION_ROOT=%~dp0.."
set "ISOLATION_OUT=%ISOLATION_ROOT%\build-clangcl\tests"
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%ISOLATION_ROOT%\tests\generate_color_isolation_test.py" || exit /b 1
if not exist "%ISOLATION_OUT%" mkdir "%ISOLATION_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%ISOLATION_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%ISOLATION_OUT%" /I"%ISOLATION_ROOT%\project" /I"%ISOLATION_ROOT%\project\external\phnt" /I"%ISOLATION_ROOT%\vcpkg_installed\x64-windows-static\include" "%ISOLATION_ROOT%\tests\color_isolation_test.cpp" "%ISOLATION_ROOT%\project\external\xdraw\xdraw.cpp" "%ISOLATION_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:color_isolation_test.exe /link /OPT:REF /LIBPATH:"%ISOLATION_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
color_isolation_test.exe || exit /b 1
popd



