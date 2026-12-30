@echo off
rem Builds the host tests with MSVC (Visual Studio 2022) and runs the unit tests.
rem   build.bat           build + run unit tests
rem   build.bat nobuildrun   build only
setlocal
set VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat
if not exist "%VCVARS%" set VCVARS=C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat
if not exist "%VCVARS%" set VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat
call "%VCVARS%" >nul || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
set CORE=..\lib\core\src
set FLAGS=/nologo /std:c++17 /EHsc /W4 /WX /wd4996 /Zi /Od /I %CORE% /Fo:out\ /Fd:out\
cl %FLAGS% test_core.cpp %CORE%\sixten_protocol.cpp %CORE%\sixten_link.cpp %CORE%\sixten_remote.cpp /Fe:out\test_core.exe || exit /b 1
cl %FLAGS% sim_client.cpp %CORE%\sixten_protocol.cpp %CORE%\sixten_link.cpp %CORE%\sixten_remote.cpp ws2_32.lib /Fe:out\sim_client.exe || exit /b 1
if "%1"=="nobuildrun" exit /b 0
out\test_core.exe
