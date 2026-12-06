@echo off
setlocal
set "PERSISTENCE_ROOT=%~dp0.."
set "PERSISTENCE_OUT=%PERSISTENCE_ROOT%\build-clangcl\tests"
if not exist "%PERSISTENCE_OUT%" mkdir "%PERSISTENCE_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%PERSISTENCE_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /O2 /MT /I"%PERSISTENCE_ROOT%\project" "%PERSISTENCE_ROOT%\tests\skin_persistence_test.cpp" /Fe:skin_persistence_test.exe || exit /b 1
skin_persistence_test.exe || exit /b 1
popd
