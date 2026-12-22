@echo off
setlocal
set "deploy="
if "%~1"=="" set "deploy=--deploy"
py -3.10 -u "%~dp0update.py" %deploy% %*
set "result=%errorlevel%"
echo.
if not "%result%"=="0" echo Update failed. See the messages above.
pause
exit /b %result%
