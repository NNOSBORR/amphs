@echo off
setlocal
set "MODEL_ROOT=%~dp0.."
set "MODEL_OUT=%MODEL_ROOT%\build-clangcl\player-model-tests"
if not exist "%MODEL_OUT%" mkdir "%MODEL_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
for /f "usebackq delims=" %%P in ("%MODEL_ROOT%\..\..\..\graphify-out\.graphify_python") do set "MODEL_PYTHON=%%P"
"%MODEL_PYTHON%" "%~dp0generate_player_models_test.py" %* || exit /b 1
pushd "%MODEL_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /I"%MODEL_OUT%" "%MODEL_ROOT%\tests\player_models_test.cpp" /Fe:player_models_test.exe || exit /b 1
player_models_test.exe
set "MODEL_EXIT=%ERRORLEVEL%"
popd
exit /b %MODEL_EXIT%
