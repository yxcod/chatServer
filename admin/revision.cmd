@echo off
setlocal
cd /d "%~dp0.."
set "revision=unknown"
for /f %%g in ('git rev-parse --short HEAD 2^>nul') do set "revision=%%g"
git diff --quiet HEAD -- . >nul 2>&1
if errorlevel 1 if not "%revision%"=="unknown" set "revision=%revision%-dirty"
>AdminBuild.generated.h echo #define ADMIN_REVISION "%revision%"
