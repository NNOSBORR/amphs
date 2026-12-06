@echo off
setlocal
set "WORLD_ROOT=%~dp0.."
set "WORLD_OUT=%WORLD_ROOT%\build-clangcl\recorder-world-visual"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
for /f "usebackq delims=" %%P in ("%WORLD_ROOT%\..\..\..\graphify-out\.graphify_python") do set "WORLD_PYTHON=%%P"
"%WORLD_PYTHON%" "%~dp0generate_recorder_world_visual.py" || exit /b 1
pushd "%WORLD_OUT%"
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /std:c++latest /EHsc /O2 /MT /D_CRT_SECURE_NO_WARNINGS /I"%WORLD_OUT%" /I"%WORLD_ROOT%\project" /I"%WORLD_ROOT%\project\external\phnt" /I"%WORLD_ROOT%\vcpkg_installed\x64-windows-static\include" "%WORLD_ROOT%\tests\recorder_world_visual.cpp" "%WORLD_ROOT%\project\external\xdraw\xdraw.cpp" /Fe:recorder_world_visual.exe /link /LIBPATH:"%WORLD_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib || exit /b 1
recorder_world_visual.exe || exit /b 1
python -c "from PIL import Image; from pathlib import Path; Image.frombytes('RGBA',(1024,710),Path('recorder_world_markers.rgba').read_bytes()).save('recorder_world_markers.png')" || exit /b 1
popd
