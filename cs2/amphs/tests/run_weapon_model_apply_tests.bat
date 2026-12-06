@echo off
setlocal
set "MODEL_APPLY_ROOT=%~dp0.."
set "MODEL_APPLY_OUT=%MODEL_APPLY_ROOT%\build-clangcl\tests"
python "%MODEL_APPLY_ROOT%\tests\generate_weapon_model_apply_test.py" || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%MODEL_APPLY_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /MT /I"%MODEL_APPLY_OUT%" "%MODEL_APPLY_ROOT%\tests\weapon_model_apply_test.cpp" /Fe:weapon_model_apply_test.exe || exit /b 1
weapon_model_apply_test.exe
set "MODEL_APPLY_RESULT=%ERRORLEVEL%"
popd
exit /b %MODEL_APPLY_RESULT%
