@echo off
setlocal
set "LIST_ROOT=%~dp0.."
set "LIST_OUT=%LIST_ROOT%\build-clangcl\player-list-tests"
if not exist "%LIST_OUT%" mkdir "%LIST_OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
pushd "%LIST_OUT%"
if "%~1"=="--network" goto network
if "%~1"=="--engine" goto engine
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /w /std:c++latest /EHsc /O2 /MT /DAMPHS_PREVIEW /DAMPHS_PLAYER_LIST_TEST /D_CRT_SECURE_NO_WARNINGS /I"%LIST_ROOT%\project" /I"%LIST_ROOT%\project\external\phnt" /I"%LIST_ROOT%\vcpkg_installed\x64-windows-static\include" "%LIST_ROOT%\tests\player_list_test.cpp" "%LIST_ROOT%\project\external\xdraw\xdraw.cpp" "%LIST_ROOT%\project\external\xdraw\xui\xui.cpp" /Fe:player_list_test.exe /link /LIBPATH:"%LIST_ROOT%\vcpkg_installed\x64-windows-static\lib" freetype.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib uuid.lib advapi32.lib winhttp.lib shell32.lib || exit /b 1
player_list_test.exe || exit /b 1
node "%LIST_ROOT%\tests\player_vote_test.js" player_vote.js || exit /b 1
:engine
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /w /std:c++latest /EHsc /O2 /Gy /arch:AVX2 /MT /DAMPHS_PLAYER_LIST_TEST /D_CRT_SECURE_NO_WARNINGS /I"%LIST_ROOT%\project" /I"%LIST_ROOT%\project\external\phnt" "%LIST_ROOT%\tests\player_list_engine_test.cpp" "%LIST_ROOT%\project\utilities\memory\memory.cpp" /Fe:player_list_engine_test.exe /link /OPT:REF advapi32.lib user32.lib || exit /b 1
player_list_engine_test.exe || exit /b 1
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /w /std:c++latest /EHsc /O2 /MT /I"%LIST_ROOT%\project" /I"%LIST_ROOT%\project\external\phnt" "%LIST_ROOT%\tests\steam_overlay_test.cpp" /Fe:steam_overlay_test.exe || exit /b 1
steam_overlay_test.exe || exit /b 1
popd


exit /b 0
:network
"C:\Program Files\LLVM\bin\clang-cl.exe" /nologo /w /std:c++latest /EHsc /O2 /MT /I"%LIST_ROOT%\project" /I"%LIST_ROOT%\project\external\phnt" "%LIST_ROOT%\tests\player_reputation_network_test.cpp" /Fe:player_reputation_network_test.exe /link advapi32.lib winhttp.lib || exit /b 1
player_reputation_network_test.exe || exit /b 1
popd
