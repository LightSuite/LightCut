@echo off
setlocal
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
pushd "%ROOT%"
powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\scripts\build.ps1"
if errorlevel 1 (popd & exit /b 1)
build\LightCut-tests.exe
if errorlevel 1 (popd & exit /b 1)
popd
echo BUILD_OK
exit /b 0
