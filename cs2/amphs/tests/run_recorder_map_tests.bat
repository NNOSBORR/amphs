@echo off
setlocal
set "RECORDER_MAP_ROOT=%~dp0.."
set "RECORDER_MAP_OUT=%RECORDER_MAP_ROOT%\build-clangcl\tests"
if not exist "%RECORDER_MAP_OUT%" mkdir "%RECORDER_MAP_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%RECORDER_MAP_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHa /O2 /MT /D_CRT_SECURE_NO_WARNINGS /I"%RECORDER_MAP_ROOT%\project" "%RECORDER_MAP_ROOT%\tests\recorder_map_test.cpp" "%RECORDER_MAP_ROOT%\project\core\features\movement\impl\recorder_map.cpp" /Fe:recorder_map_test.exe || exit /b 1
recorder_map_test.exe || exit /b 1
popd
