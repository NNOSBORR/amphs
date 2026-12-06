@echo off
setlocal
set "RANDOM_ROOT=%~dp0.."
set "RANDOM_OUT=%RANDOM_ROOT%\build-clangcl\random-tests"
if not exist "%RANDOM_OUT%" mkdir "%RANDOM_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%RANDOM_ROOT%\tests\generate_random_loadout_test.py" || exit /b 1
pushd "%RANDOM_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /I"%RANDOM_OUT%" /I"%RANDOM_ROOT%\project" "%RANDOM_ROOT%\tests\random_loadout_test.cpp" /Fe:random_loadout_test.exe || exit /b 1
random_loadout_test.exe || exit /b 1
popd
