@echo off
setlocal
set "EQUIPMENT_ROOT=%~dp0.."
set "EQUIPMENT_OUT=%EQUIPMENT_ROOT%\build-clangcl\equipment-tests"
if not exist "%EQUIPMENT_OUT%" mkdir "%EQUIPMENT_OUT%"
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%~dp0generate_equipment_test.py" || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%EQUIPMENT_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /O2 /MT /I"%EQUIPMENT_OUT%" /I"%EQUIPMENT_ROOT%\project" "%~dp0equipment_test.cpp" /Fe:equipment_test.exe || exit /b 1
equipment_test.exe %* || exit /b 1
popd
