@echo off
setlocal
cd /d "%~dp0"
sim.exe
if errorlevel 1 goto failed
echo.
echo Small example: 3 requests, batch 2, KV 32
sim.exe demo.txt 2 32
if errorlevel 1 goto failed
echo.
echo Finished. See averages.csv and custom_trace.csv
pause
exit /b 0
:failed
echo Run failed. Please check the input or close open spreadsheets.
pause
exit /b 1
