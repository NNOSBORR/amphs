@echo off
setlocal
set "RESOLVER_ROOT=%~dp0.."
set "RESOLVER_OUT=%RESOLVER_ROOT%\build-clangcl\tests"
python "%RESOLVER_ROOT%\tests\generate_preview_entity_resolver_test.py" %* || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%RESOLVER_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /MT /I"%RESOLVER_OUT%" "%RESOLVER_ROOT%\tests\preview_entity_resolver_test.cpp" /Fe:preview_entity_resolver_test.exe || exit /b 1
preview_entity_resolver_test.exe
set "RESOLVER_RESULT=%ERRORLEVEL%"
popd
exit /b %RESOLVER_RESULT%
