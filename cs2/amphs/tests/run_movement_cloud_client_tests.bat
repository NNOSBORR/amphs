@echo off
setlocal
set "MOVEMENT_CLOUD_ROOT=%~dp0.."
set "MOVEMENT_CLOUD_OUT=%MOVEMENT_CLOUD_ROOT%\build-clangcl\tests"
python "%MOVEMENT_CLOUD_ROOT%\tests\generate_movement_cloud_client_test.py" || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%MOVEMENT_CLOUD_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /I"%MOVEMENT_CLOUD_OUT%" /I"%MOVEMENT_CLOUD_ROOT%\project" "%MOVEMENT_CLOUD_ROOT%\tests\movement_cloud_client_test.cpp" /Fe:movement_cloud_client_test.exe || exit /b 1
movement_cloud_client_test.exe || exit /b 1
popd
