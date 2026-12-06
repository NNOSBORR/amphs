@echo off
setlocal
set "WEATHER_ROOT=%~dp0.."
set "WEATHER_OUT=%WEATHER_ROOT%\build-clangcl\weather-tests"
if not exist "%WEATHER_OUT%" mkdir "%WEATHER_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%WEATHER_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%WEATHER_ROOT%\project" /I"%WEATHER_ROOT%\project\external\phnt" /I"%WEATHER_ROOT%\vcpkg_installed\x64-windows-static\include" "%WEATHER_ROOT%\tests\weather_settings_test.cpp" "%WEATHER_ROOT%\project\external\xdraw\xdraw.cpp" "%WEATHER_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:weather_settings_test.exe /link /OPT:REF /LIBPATH:"%WEATHER_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
weather_settings_test.exe || exit /b 1
popd
