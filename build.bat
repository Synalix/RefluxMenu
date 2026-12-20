@echo off
setlocal

set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do (
        set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
    )
)
call "%VCVARS%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] MSVC x64 environment init failed.
    exit /b 1
)

rem Profiles: "build.bat" = release (output in build\), "build.bat dev" = dev (output in build-dev\).
rem Dev adds debug symbols and a DEV badge, is named RefluxMenu-DEV.exe, and never updates itself from GitHub.
rem Dev builds are for testing only: they are never published to the public repo.
set "OUT=build"
set "EXE=RefluxMenu.exe"
set "PROF="
set "LNK="
if /i "%~1"=="dev" set "OUT=build-dev"
if /i "%~1"=="dev" set "EXE=RefluxMenu-DEV.exe"
if /i "%~1"=="dev" set "PROF=/DREFLUX_DEV_BUILD /Zi"
if /i "%~1"=="dev" set "LNK=/DEBUG"

if not exist "%~dp0%OUT%" mkdir "%~dp0%OUT%"
pushd "%~dp0%OUT%"

echo [1/4] Compiling shared overlay_ui.obj...
cl /nologo /c /O2 /MT /EHsc /utf-8 /std:c++17 /W3 /DNOMINMAX /DUNICODE /D_UNICODE %PROF% "%~dp0src\overlay_ui.cpp" /Fo:"overlay_ui.obj"
if errorlevel 1 ( popd & exit /b 1 )

echo [2/4] Building RefluxCore.dll (Swappable In-Game Core + UE5 Reflection + Updater)...
cl /nologo /O2 /MT /EHsc /utf-8 /std:c++17 /W3 /DNOMINMAX /DUNICODE /D_UNICODE %PROF% /LD ^
    "%~dp0src\core_entry.cpp" overlay_ui.obj ^
    /Fe:"RefluxCore.dll" /link %LNK% user32.lib gdi32.lib d2d1.lib dwrite.lib shell32.lib ole32.lib winhttp.lib
if errorlevel 1 ( popd & exit /b 1 )

echo [3/4] Building version.dll (Tiny Permanent Proxy + Self-Healing Loader Stub)...
ml64 /nologo /c /Fo"version_trampolines.obj" "%~dp0src\version_proxy.asm"
if errorlevel 1 ( popd & exit /b 1 )

cl /nologo /O2 /MT /EHsc /utf-8 /std:c++17 /W3 /DNOMINMAX /DUNICODE /D_UNICODE %PROF% /LD ^
    "%~dp0src\version_proxy.cpp" version_trampolines.obj ^
    /Fe:"version.dll" /link %LNK% /DEF:"%~dp0src\version.def" user32.lib shell32.lib ole32.lib
if errorlevel 1 ( popd & exit /b 1 )

echo [4/4] Building %EXE% (Launcher, with RefluxCore.dll and version.dll built in)...
rc /nologo /fo "RefluxMenu.res" "%~dp0src\app.rc"
if errorlevel 1 ( popd & exit /b 1 )
cl /nologo /O2 /MT /EHsc /utf-8 /std:c++17 /W3 /DNOMINMAX /DUNICODE /D_UNICODE %PROF% "%~dp0src\main_launcher.cpp" overlay_ui.obj ^
    /Fe:"%EXE%" /link %LNK% /SUBSYSTEM:WINDOWS RefluxMenu.res user32.lib gdi32.lib d2d1.lib dwrite.lib shell32.lib ole32.lib winhttp.lib
if errorlevel 1 ( popd & exit /b 1 )

popd
echo [OK] Built %EXE% (single file, DLLs inside) plus RefluxCore.dll and version.dll in %OUT%\
exit /b 0
