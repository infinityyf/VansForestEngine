@echo off
setlocal
python "%~dp0probe.py" %*
exit /b %ERRORLEVEL%
