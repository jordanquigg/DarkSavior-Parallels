@echo off
setlocal
pushd "%~dp0"
python build_port.py %*
set "RESULT=%ERRORLEVEL%"
popd
if not "%RESULT%"=="0" pause
exit /b %RESULT%
