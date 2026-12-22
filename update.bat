@echo off
setlocal
py -3.10 -u "%~dp0update.py" %*
set "result=%errorlevel%"
echo.
if not "%result%"=="0" echo Update failed. See the messages above.
pause
exit /b %result%
