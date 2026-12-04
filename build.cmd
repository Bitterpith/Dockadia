@echo off
setlocal
pushd "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto missing
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VS_INSTALL=%%I"
if not defined VS_INSTALL goto missing
call "%VS_INSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto missing
if not exist out\obj mkdir out\obj
cl /nologo /std:c++20 /O2 /W4 /WX /utf-8 /EHsc /MT /DUNICODE /D_UNICODE /LD /DWINRT_NO_SOURCE_LOCATION ^
    /Foout\obj\ /Feout\obj\DockadiaTaskbarScene16.dll src\taskbar\background_extension.cpp ^
    /link /Brepro /EXPORT:DllGetClassObject,PRIVATE /EXPORT:DllCanUnloadNow,PRIVATE user32.lib ole32.lib oleaut32.lib windowsapp.lib shlwapi.lib shcore.lib comctl32.lib
if errorlevel 1 goto failed
fc /b out\obj\DockadiaTaskbarScene16.dll out\DockadiaTaskbarScene16.dll >nul 2>&1
if not errorlevel 1 goto build_app
move /y out\obj\DockadiaTaskbarScene16.dll out\DockadiaTaskbarScene16.dll >nul 2>&1
if not errorlevel 1 goto build_app
rem Explorer can keep the previous extension mapped until the shell restarts.
ren out\DockadiaTaskbarScene16.dll DockadiaTaskbarScene16.active-%RANDOM%-%RANDOM%.dll
if errorlevel 1 goto failed
move /y out\obj\DockadiaTaskbarScene16.dll out\DockadiaTaskbarScene16.dll >nul
if errorlevel 1 goto failed
:build_app
rc /nologo /fo out\obj\app.res src\app\app.rc
if errorlevel 1 goto failed
rc /nologo /fo out\obj\watercolor.res src\themes\watercolor_aquarium\watercolor.rc
if errorlevel 1 goto failed
rc /nologo /fo out\obj\pond.res src\themes\moonlit_lily_pond\pond.rc
if errorlevel 1 goto failed
rc /nologo /fo out\obj\cat.res src\games\stray_cat\cat.rc
if errorlevel 1 goto failed
rc /nologo /fo out\obj\janitor.res src\games\zero_gravity_janitor\janitor.rc
if errorlevel 1 goto failed
cl /nologo /std:c++20 /O2 /W4 /WX /utf-8 /EHsc /MT /DUNICODE /D_UNICODE /Isrc /Foout\ /Feout\obj\Dockadia.exe ^
    src\app\main.cpp src\app\scene_host.cpp src\app\scene_catalog.cpp src\taskbar\background.cpp ^
    src\rendering\sprite_pixels.cpp src\rendering\materials\frost.cpp ^
    src\themes\glass\glass.cpp ^
    src\themes\watercolor_aquarium\watercolor.cpp src\themes\watercolor_aquarium\motion.cpp ^
    src\themes\moonlit_lily_pond\pond.cpp src\games\stray_cat\stray_cat.cpp ^
    src\games\zero_gravity_janitor\janitor.cpp ^
    src\themes\mist_glow\mist_glow.cpp src\audio\playback\playback_audio.cpp ^
    src\themes\mist_glow\mist_waves.cpp ^
    src\rendering\palette\page_palette.cpp ^
    src\audio\playback\playback_spectrum.cpp ^
    src\audio\light_pad\light_pad_analysis.cpp ^
    src\themes\beat_grid\beat_grid.cpp src\themes\default_background\default_background.cpp ^
    out\obj\app.res out\obj\watercolor.res out\obj\pond.res out\obj\cat.res out\obj\janitor.res ^
    /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED user32.lib gdi32.lib dwmapi.lib shell32.lib advapi32.lib ^
    ole32.lib oleaut32.lib windowscodecs.lib mmdevapi.lib windowsapp.lib
if errorlevel 1 goto failed
mt.exe -nologo -inputresource:out\obj\Dockadia.exe;#1 -out:out\obj\Dockadia.embedded.manifest
if errorlevel 1 goto failed
move /y out\obj\Dockadia.exe out\Dockadia.exe >nul
:failed
set "BUILD_EXIT=%ERRORLEVEL%"
popd
exit /b %BUILD_EXIT%

:missing
echo Install MSVC x64/x86 and a Windows 11 SDK in Visual Studio Build Tools.
popd
exit /b 1
