@echo off
echo ================================================
echo  MTFC - Multithreaded File Compressor
echo  Starting all services...
echo ================================================
echo.

:: Check if C++ server binary exists
if not exist "compression-service\mtfc_server.exe" (
    echo [!] C++ server not compiled yet. Running build...
    cd compression-service
    call build.bat
    cd ..
)

echo [1/2] Starting C++ Compression Engine on port 9000...
start "MTFC C++ Engine" cmd /c "cd compression-service && set PATH=C:\Strawberry\c\bin;%PATH% && mtfc_server.exe --port=9000 --threads=%NUMBER_OF_PROCESSORS%"

timeout /t 1 /nobreak >nul

echo [2/2] Starting Next.js Frontend on port 3000...
start "MTFC Frontend" cmd /c "cd frontend && npm run dev"

echo.
echo ================================================
echo  MTFC is running!
echo.
echo  Frontend:    http://localhost:3000
echo  C++ Engine:  http://localhost:9000/health
echo ================================================
echo.
echo Press any key to open in browser...
pause >nul
start "" "http://localhost:3000"
