@echo off
setlocal
set "SOUND_ROOT=%~dp0.."
set "SOUND_OUT=%SOUND_ROOT%\build-clangcl\sound-tests"
if not exist "%SOUND_OUT%" mkdir "%SOUND_OUT%"
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%SOUND_ROOT%\tests\generate_sound_delivery_test.py" %* || exit /b 1
"%APPDATA%\uv\tools\graphifyy\Scripts\python.exe" "%SOUND_ROOT%\tests\verify_native_footstep.py" || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%SOUND_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /Gy /MT /DAMPHS_PREVIEW /D_CRT_SECURE_NO_WARNINGS /I"%SOUND_OUT%" /I"%SOUND_ROOT%\project" /I"%SOUND_ROOT%\project\external\phnt" /I"%SOUND_ROOT%\vcpkg_installed\x64-windows-static\include" "%SOUND_ROOT%\tests\sound_esp_test.cpp" "%SOUND_ROOT%\project\utilities\math\math.cpp" "%SOUND_ROOT%\project\external\xdraw\xdraw.cpp" "%SOUND_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:sound_esp_test.exe /link /OPT:REF /LIBPATH:"%SOUND_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
sound_esp_test.exe || exit /b 1
popd
