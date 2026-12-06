@echo off
setlocal
set "WEATHER_ROOT=%~dp0.."
set "WEATHER_OUT=%WEATHER_ROOT%\build-clangcl\weather-tests"
if not exist "%WEATHER_OUT%" mkdir "%WEATHER_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%WEATHER_OUT%"
cl /nologo /std:c++20 /EHsc /W4 "%~dp0weather_resources.cpp" /Fe:weather_resources.exe || exit /b 1
weather_resources.exe || exit /b 1
popd
