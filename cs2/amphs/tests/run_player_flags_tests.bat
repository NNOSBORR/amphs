@echo off
setlocal
set "PF_ROOT=%~dp0.."
set "PF_OUT=%PF_ROOT%\build-clangcl\player-flags-tests"
if not exist "%PF_OUT%" mkdir "%PF_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%PF_OUT%"
rem O stub do xdraw vem ANTES de project\ no include path.
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /W4 /D_CRT_SECURE_NO_WARNINGS /I"%PF_ROOT%\tests\stubs\player_flags" /I"%PF_ROOT%\project" "%PF_ROOT%\tests\player_flags_test.cpp" /Fe:player_flags_test.exe || (popd & exit /b 1)
"%PF_OUT%\player_flags_test.exe" || (popd & exit /b 1)
popd
