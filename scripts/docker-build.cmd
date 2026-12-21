@echo off
rem Windows: builds the firmware with Docker into dist\.
rem Usage: scripts\docker-build.cmd [board|all] ["NAME=value NAME=value"]
setlocal
cd /d "%~dp0.."
set "BOARD=%~1"
if "%BOARD%"=="" set "BOARD=xiao_esp32c5"
set "DOCKER_BUILDKIT=1"
docker build --progress=plain -f docker\Dockerfile.builder -t odelic-builder .
if errorlevel 1 exit /b 1
docker build --progress=plain -f docker\Dockerfile --build-arg "BOARD=%BOARD%" --build-arg "OPTIONS=%~2" --output dist .
if errorlevel 1 exit /b 1
echo Firmware is in %cd%\dist\
