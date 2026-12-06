@echo off
setlocal
set "AMMO_ROOT=%~dp0.."
set "AMMO_OUT=%AMMO_ROOT%\build-clangcl\ammo-tests"
if not exist "%AMMO_OUT%" mkdir "%AMMO_OUT%"
"%LOCALAPPDATA%\Programs\Python\Python312\python.exe" "%AMMO_ROOT%\tests\generate_ammo_test.py" %* || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%AMMO_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /w /std:c++latest /EHsc /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%AMMO_OUT%" /I"%AMMO_ROOT%\project" /I"%AMMO_ROOT%\project\external\phnt" /I"%AMMO_ROOT%\vcpkg_installed\x64-windows-static\include" "%AMMO_ROOT%\tests\ammo_bar_test.cpp" "%AMMO_ROOT%\project\utilities\math\math.cpp" "%AMMO_ROOT%\project\external\xdraw\xdraw.cpp" "%AMMO_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:ammo_bar_test.exe /link /OPT:REF /LIBPATH:"%AMMO_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
ammo_bar_test.exe || exit /b 1
popd
