@echo off
cd /d "%~dp0"
py -3 studio\workshop89.py
if errorlevel 1 pause
