@echo off
setlocal
set "MR_ROOT=%~dp0.."
set "MR_OUT=%MR_ROOT%\build-clangcl\tests"
python "%MR_ROOT%\tests\generate_material_review_test.py" %* || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%MR_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /EHsc /std:c++latest /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%MR_ROOT%\project" /I"%MR_ROOT%\project\external\phnt" /I"%MR_ROOT%\vcpkg_installed\x64-windows-static\include" /I"%MR_OUT%" "%MR_ROOT%\tests\material_review_test.cpp" /Fe:material_review_test.exe /link /OPT:REF || exit /b 1
material_review_test.exe || exit /b 1
popd
