@echo off
setlocal
pushd "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto missing
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VS_INSTALL=%%I"
if not defined VS_INSTALL goto missing
call "%VS_INSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto missing
if not exist out mkdir out
cl /nologo /std:c++20 /O2 /W4 /WX /utf-8 /EHsc /MT /DUNICODE /D_UNICODE /Foout\ /Feout\Dockadia.exe src\main.cpp src\frost.cpp src\dxgi_glass.cpp /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib dwmapi.lib shell32.lib advapi32.lib d3d11.lib d3dcompiler.lib dxgi.lib dcomp.lib ole32.lib delayimp.lib /DELAYLOAD:d3d11.dll /DELAYLOAD:d3dcompiler_47.dll /DELAYLOAD:dxgi.dll /DELAYLOAD:dcomp.dll
set "BUILD_EXIT=%ERRORLEVEL%"
popd
exit /b %BUILD_EXIT%

:missing
echo Install MSVC x64/x86 and a Windows 11 SDK in Visual Studio Build Tools.
popd
exit /b 1
