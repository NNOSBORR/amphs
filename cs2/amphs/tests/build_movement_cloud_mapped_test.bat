@echo off
setlocal
set "MAPCLOUD_ROOT=%~dp0.."
set "MAPCLOUD_OUT=%MAPCLOUD_ROOT%\build-clangcl\tests"
python "%MAPCLOUD_ROOT%\tests\generate_movement_cloud_client_test.py" || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%MAPCLOUD_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /Zc:threadSafeInit- /I"%MAPCLOUD_OUT%" /I"%MAPCLOUD_ROOT%\project" /LD "%MAPCLOUD_ROOT%\tests\movement_cloud_mapped_fixture.cpp" /Fe:movement_cloud_mapped_fixture.dll || exit /b 1
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT "%MAPCLOUD_ROOT%\tests\movement_cloud_mapped_host.cpp" /Fe:movement_cloud_mapped_host.exe || exit /b 1
popd
