@echo off
setlocal
set "GLOVE_ROOT=%~dp0.."
set "GLOVE_OUT=%GLOVE_ROOT%\build-clangcl\tests"
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%GLOVE_ROOT%\tests\generate_glove_tint_test.py" || exit /b 1
if not exist "%GLOVE_OUT%" mkdir "%GLOVE_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%GLOVE_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%GLOVE_OUT%" /I"%GLOVE_ROOT%\project" /I"%GLOVE_ROOT%\project\external\phnt" /I"%GLOVE_ROOT%\vcpkg_installed\x64-windows-static\include" "%GLOVE_ROOT%\tests\glove_tint_test.cpp" "%GLOVE_ROOT%\project\external\xdraw\xdraw.cpp" "%GLOVE_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:glove_tint_test.exe /link /OPT:REF /LIBPATH:"%GLOVE_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
glove_tint_test.exe || exit /b 1
popd



