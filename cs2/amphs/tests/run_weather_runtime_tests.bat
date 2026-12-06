@echo off
setlocal
set "WEATHER_ROOT=%~dp0.."
set "WEATHER_OUT=%WEATHER_ROOT%\build-clangcl\weather-tests"
set "WEATHER_PYTHON=%~1"
if not defined WEATHER_PYTHON set "WEATHER_PYTHON=python"
"%WEATHER_PYTHON%" "%~dp0prepare_weather_runtime_test.py" || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%WEATHER_OUT%"
cl /nologo /std:c++20 /EHsc /W4 /I"%WEATHER_ROOT%\project" weather_runtime_test.cpp /Fe:weather_runtime_test.exe || exit /b 1
weather_runtime_test.exe || exit /b 1
popd
