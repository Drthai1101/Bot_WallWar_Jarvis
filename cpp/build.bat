@echo off
rem Bien dich bot online hoac trinh mo phong local voi giao dien Win32.
cd /d "%~dp0"
set "source=main.cpp"
set "target=bot.exe"
if /i "%~1"=="local" (
  set "source=local_test.cpp"
  set "target=local_test.exe"
)
where g++ >nul 2>nul
if %errorlevel%==0 (
  g++ -O2 -std=c++17 -Wall %source% strategy.cpp -o %target% -lwinhttp -lgdi32 -luser32 -static
  goto done
)
where cl >nul 2>nul
if %errorlevel%==0 (
  cl /nologo /O2 /EHsc /std:c++17 /utf-8 %source% strategy.cpp /Fe:%target%
  goto done
)
echo Khong tim thay g++ hay cl. Cai MinGW-w64 hoac Visual Studio Build Tools.
exit /b 1
:done
if errorlevel 1 exit /b 1
echo.
if /i "%~1"=="local" (
  echo Cach dung: .\local_test.exe [--headless]
) else (
  echo Cach dung: .\bot.exe --token TOKEN_CUA_DOI [--server URL] [--match ID_VAN]
)
