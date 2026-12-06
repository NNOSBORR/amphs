@echo off
setlocal
set "RD_ROOT=%~dp0.."
set "RD_OUT=%RD_ROOT%\build-clangcl\readiness-tests"
if not exist "%RD_OUT%" mkdir "%RD_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /W3 /std:c++latest /EHsc /O2 /MT /I"%RD_ROOT%\project" "%RD_ROOT%\tests\readiness_test.cpp" /Fo"%RD_OUT%\\" /Fe"%RD_OUT%\readiness_test.exe" || exit /b 1
"%RD_OUT%\readiness_test.exe" || exit /b 1
