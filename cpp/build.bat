@echo off
setlocal
rem Build the Win32 online bot, the local arena with playback, or both.
cd /d "%~dp0"
where g++ >nul 2>nul
if not errorlevel 1 (
  set "compiler=g++"
) else (
  where cl >nul 2>nul
  if errorlevel 1 (
    echo Khong tim thay g++ hay cl. Cai MinGW-w64 hoac Visual Studio Build Tools.
    exit /b 1
  )
  set "compiler=cl"
)

if /i "%~1"=="local" goto local
if /i "%~1"=="all" (
  call :online
  if errorlevel 1 exit /b 1
  goto local
)
if not "%~1"=="" if /i not "%~1"=="online" (
  echo Cach dung: build.bat [online^|local^|all]
  exit /b 2
)
goto online

:online
if "%compiler%"=="g++" (
  g++ -O2 -std=c++17 -Wall main.cpp strategy.cpp -o bot.exe -lwinhttp -lgdi32 -luser32 -static
) else (
  cl /nologo /O2 /EHsc /std:c++17 /utf-8 main.cpp strategy.cpp /Fe:bot.exe
)
if errorlevel 1 exit /b 1
echo Cach dung: .\bot.exe [--token TOKEN_CUA_DOI] [--server URL] [--match ID_VAN]
exit /b 0

:local
if "%compiler%"=="g++" (
  g++ -O2 -std=c++17 -Wall local_test.cpp strategy.cpp boss_rival.cpp -o local_test.exe -lgdi32 -luser32 -static
) else (
  cl /nologo /O2 /EHsc /std:c++17 /utf-8 local_test.cpp strategy.cpp boss_rival.cpp /Fe:local_test.exe /link gdi32.lib user32.lib
)
if errorlevel 1 exit /b 1
echo Cach dung: .\local_test.exe --gui hoac .\local_test.exe --all18 --swap
exit /b 0
