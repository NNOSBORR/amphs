@echo off
setlocal
set "CUSTOM_PREVIEW_ROOT=%~dp0.."
set "CUSTOM_PREVIEW_OUT=%CUSTOM_PREVIEW_ROOT%\build-clangcl\tests"
python "%CUSTOM_PREVIEW_ROOT%\tests\generate_custom_model_preview_test.py" || exit /b 1
python "%CUSTOM_PREVIEW_ROOT%\tests\generate_preview_panel_test.py" || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%CUSTOM_PREVIEW_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /MT /I"%CUSTOM_PREVIEW_ROOT%\project" /I"%CUSTOM_PREVIEW_OUT%" "%CUSTOM_PREVIEW_ROOT%\tests\custom_model_preview_test.cpp" /Fe:custom_model_preview_test.exe || exit /b 1
custom_model_preview_test.exe || exit /b 1
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /MT /I"%CUSTOM_PREVIEW_ROOT%\project" preview_panel_builder_test.cpp /Fe:preview_panel_builder_test.exe || exit /b 1
preview_panel_builder_test.exe || exit /b 1
node "%CUSTOM_PREVIEW_ROOT%\tests\preview_panel_script_test.js" || exit /b 1
popd
