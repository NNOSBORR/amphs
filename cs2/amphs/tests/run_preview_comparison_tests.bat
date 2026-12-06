@echo off
setlocal
set "COMPARE_ROOT=%~dp0.."
set "COMPARE_OUT=%COMPARE_ROOT%\build-clangcl\tests"
if not exist "%COMPARE_OUT%" mkdir "%COMPARE_OUT%"
python "%COMPARE_ROOT%\tests\generate_preview_panel_test.py" || exit /b 1
python "%COMPARE_ROOT%\tests\generate_preview_model_test.py" %* || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%COMPARE_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%COMPARE_ROOT%\project" /I"%COMPARE_ROOT%\project\external\phnt" /I"%COMPARE_ROOT%\vcpkg_installed\x64-windows-static\include" "%COMPARE_ROOT%\tests\preview_comparison_test.cpp" "%COMPARE_ROOT%\project\external\xdraw\xdraw.cpp" "%COMPARE_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:preview_comparison_test.exe /link /OPT:REF /LIBPATH:"%COMPARE_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
preview_comparison_test.exe || exit /b 1
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /MT preview_panel_builder_test.cpp /Fe:preview_panel_builder_test.exe || exit /b 1
preview_panel_builder_test.exe || exit /b 1
node "%COMPARE_ROOT%\tests\preview_panel_script_test.js" || exit /b 1
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++20 /EHsc /MT /I"%COMPARE_ROOT%\project" /I"%COMPARE_OUT%" "%COMPARE_ROOT%\tests\preview_model_test.cpp" /Fe:preview_model_test.exe || exit /b 1
preview_model_test.exe || exit /b 1
popd
