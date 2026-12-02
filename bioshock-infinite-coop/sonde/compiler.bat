@echo off
rem Builds 32-bit DLLs into sonde\build\:
rem - d3d11.dll (test instances)
rem - dinput8.dll (test instance guards)
rem - joueur\d3d11.dll (player release build with COOP_JOUEUR, no test pipe)
if exist "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" (
    call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
) else (
    call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
)
set DEPOT=%~dp0..
set SRC=%DEPOT%\externe_bi_sonde
set IMGUI=%DEPOT%\..\externe_imgui
if not exist "%~dp0build\joueur" mkdir "%~dp0build\joueur"
cd /d "%~dp0build"
del /q d3d11.dll dinput8.dll joueur\d3d11.dll imgui_bundle.obj 2>nul
set OPTIONS=/nologo /O2 /EHsc /MT /LD /utf-8 /W3 /std:c++17
cl /nologo /O2 /EHsc /MT /utf-8 /W3 /std:c++17 /I "%IMGUI%" /c "%~dp0imgui_bundle.cpp" || exit /b 1
cl %OPTIONS% /I "%SRC%" /I "%IMGUI%" /FI "%~dp0tube_par_copie.h" "%SRC%\bi_sonde.cpp" "%~dp0coop.cpp" imgui_bundle.obj /Fe:d3d11.dll /link /MAP:d3d11.map /DEF:"%SRC%\d3d11.def" user32.lib gdi32.lib kernel32.lib ws2_32.lib || exit /b 1
cl %OPTIONS% "%~dp0dinput8_proxy.cpp" "%~dp0garde_fichiers.cpp" "%~dp0stockage_steam.cpp" "%~dp0journal_plantage.cpp" "%~dp0sans_focus.cpp" /Fe:dinput8.dll /link /DEF:"%~dp0dinput8.def" kernel32.lib user32.lib || exit /b 1
del /q bi_sonde.obj coop.obj 2>nul
cl %OPTIONS% /DCOOP_JOUEUR /I "%SRC%" /I "%IMGUI%" /FI "%~dp0tube_par_copie.h" "%SRC%\bi_sonde.cpp" "%~dp0coop.cpp" imgui_bundle.obj /Fe:joueur\d3d11.dll /link /DEF:"%SRC%\d3d11.def" user32.lib gdi32.lib kernel32.lib ws2_32.lib || exit /b 1
del /q bi_sonde.obj coop.obj imgui_bundle.obj dinput8_proxy.obj garde_fichiers.obj stockage_steam.obj journal_plantage.obj sans_focus.obj d3d11.exp dinput8.exp joueur\d3d11.exp joueur\d3d11.lib 2>nul
if not exist d3d11.dll (echo build failed: d3d11.dll & exit /b 1)
if not exist dinput8.dll (echo build failed: dinput8.dll & exit /b 1)
if not exist joueur\d3d11.dll (echo build failed: joueur\d3d11.dll & exit /b 1)
echo built: %~dp0build\d3d11.dll %~dp0build\dinput8.dll %~dp0build\joueur\d3d11.dll
