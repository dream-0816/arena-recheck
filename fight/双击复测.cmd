@echo off
setlocal DisableDelayedExpansion
pushd "%~dp0" || exit /b 1
python -B -X utf8 guide.py
set "rc=%ERRORLEVEL%"
popd
pause
exit /b %rc%
