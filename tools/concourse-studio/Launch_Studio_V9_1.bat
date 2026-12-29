@echo off
setlocal
cd /d "%~dp0"
where dotnet >nul 2>nul
if errorlevel 1 (
 echo .NET 10 SDK is required. Install it from https://dotnet.microsoft.com/download/dotnet/10.0
 pause
 exit /b 1
)
echo Building and launching Concourse Studio V9.1...
dotnet run --project "%~dp0Studio\ConcourseStudio.csproj" --configuration Release
if errorlevel 1 (
 echo Build or launch failed. Please copy the error text for troubleshooting.
 pause
 exit /b 1
)
