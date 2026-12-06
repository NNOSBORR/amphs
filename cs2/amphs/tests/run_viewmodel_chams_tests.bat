@echo off
setlocal
set "VM_ROOT=%~dp0.."
set "VM_OUT=%VM_ROOT%\build-clangcl\tests"
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%VM_ROOT%\tests\generate_viewmodel_chams_test.py" %* || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%VM_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%VM_OUT%" /I"%VM_ROOT%\project" /I"%VM_ROOT%\project\external\phnt" /I"%VM_ROOT%\vcpkg_installed\x64-windows-static\include" "%VM_ROOT%\tests\viewmodel_chams_test.cpp" "%VM_ROOT%\project\external\xdraw\xdraw.cpp" "%VM_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:viewmodel_chams_test.exe /link /OPT:REF /LIBPATH:"%VM_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
viewmodel_chams_test.exe || exit /b 1
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%VM_ROOT%\tests\run_chams_tests.py" --out "%VM_OUT%" || exit /b 1
popd
