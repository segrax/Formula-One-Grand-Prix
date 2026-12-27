@echo off
setlocal
cd /d "%~dp0"
tar.exe -a -cf build\f1gp.zip data/1991.f1gp -C build f1gp.exe
if errorlevel 1 exit /b 1
echo Created build\f1gp.zip
