@echo off
set "MSVC=C:\PROGRA~2\Microsoft Visual Studio\18\BuildTools\VC\Tools\MSVC\14.52.37025"
set "SDK=C:\Program Files (x86)\Windows Kits\10"
set "SDKV=10.0.26100.0"
set "INCLUDE=%MSVC%\include;%SDK%\Include\%SDKV%\ucrt;%SDK%\Include\%SDKV%\um;%SDK%\Include\%SDKV%\shared;%SDK%\Include\%SDKV%\winrt;%SDK%\Include\%SDKV%\cppwinrt"
set "LIB=%MSVC%\lib\x64;%SDK%\Lib\%SDKV%\ucrt\x64;%SDK%\Lib\%SDKV%\um\x64"
set "NINJA=C:\PROGRA~2\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
set "CMAKE=C:\PROGRA~2\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
set "PATH=%MSVC%\bin\Hostx64\x64;%SDK%\bin\%SDKV%\x64;%NINJA%;%CMAKE%;%PATH%"

set "SRC=%~dp0..\i18n_inject"
set "BLD=%~dp0..\build_inject"

if not exist "%BLD%" mkdir "%BLD%"
cd /d "%BLD%"

cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_RC_COMPILER=C:/PROGRA~2/Windows/Kits/10/bin/10.0.26100.0/x64/rc.exe -DCMAKE_MT=C:/PROGRA~2/Windows/Kits/10/bin/10.0.26100.0/x64/mt.exe "%SRC%"
if errorlevel 1 goto :fail

ninja
if errorlevel 1 goto :fail

echo BUILD_INJECT_OK
exit /b 0

:fail
echo BUILD_INJECT_FAIL
exit /b 1
