@echo off
setlocal
set "KNIFE_ROOT=%~dp0.."
set "KNIFE_OUT=%KNIFE_ROOT%\build-clangcl\tests"
python "%~dp0generate_knife_animation_test.py" %* || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%KNIFE_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /O2 /MT /I"%KNIFE_ROOT%\project" /I"%KNIFE_OUT%" "%KNIFE_ROOT%\tests\knife_animation_test.cpp" /Fe:knife_animation_test.exe || exit /b 1
knife_animation_test.exe
set "KNIFE_RESULT=%ERRORLEVEL%"
popd
exit /b %KNIFE_RESULT%
