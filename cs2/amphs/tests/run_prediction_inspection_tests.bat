@echo off
setlocal
set "INSPECT_ROOT=%~dp0.."
set "INSPECT_OUT=%INSPECT_ROOT%\build-clangcl\tests"
python "%~dp0generate_prediction_inspection_test.py" %* || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%INSPECT_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /O2 /MT /I"%INSPECT_ROOT%\project" /I"%INSPECT_OUT%" "%INSPECT_ROOT%\tests\prediction_inspection_test.cpp" /Fe:prediction_inspection_test.exe || exit /b 1
prediction_inspection_test.exe
set "INSPECT_RESULT=%ERRORLEVEL%"
popd
exit /b %INSPECT_RESULT%
