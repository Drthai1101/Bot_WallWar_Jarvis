@echo off
rem Bien dich bot.exe: thu g++ (MinGW) truoc, khong co thi dung cl (MSVC, chay trong "Developer Command Prompt").
rem Chien thuat: strategy.cpp + engine.h + sim.h. File .exe chi chay tren may co CPU tuong duong (-march=native).
cd /d "%~dp0"
where g++ >nul 2>nul
if %errorlevel%==0 (
  g++ -O3 -march=native -std=c++17 -Wall main.cpp strategy.cpp -o bot.exe -lwinhttp -lgdi32 -luser32 -static
  goto done
)
where cl >nul 2>nul
if %errorlevel%==0 (
  cl /nologo /O2 /EHsc /std:c++17 /utf-8 main.cpp strategy.cpp /Fe:bot.exe
  goto done
)
echo Khong tim thay g++ hay cl. Cai MinGW-w64 hoac Visual Studio Build Tools.
exit /b 1
:done
if errorlevel 1 exit /b 1
echo.
echo Cach dung: bot.exe --token TOKEN_CUA_DOI [--server URL] [--match ID_VAN]
