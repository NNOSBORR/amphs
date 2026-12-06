@echo off
setlocal
set "BINDING_ROOT=%~dp0.."
set "BINDING_OUT=%BINDING_ROOT%\build-clangcl\equipment-tests"
python "%~dp0generate_inventory_binding_test.py" %* || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%BINDING_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /O2 /MT /I"%BINDING_ROOT%\project" /I"%BINDING_OUT%" "%BINDING_ROOT%\tests\inventory_binding_test.cpp" /Fe:inventory_binding_test.exe || exit /b 1
inventory_binding_test.exe
set "BINDING_RESULT=%ERRORLEVEL%"
popd
exit /b %BINDING_RESULT%
