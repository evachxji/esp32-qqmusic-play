@echo off
chcp 65001 >nul
python "%~dp0upload_qq_cookie.py" %*
pause
