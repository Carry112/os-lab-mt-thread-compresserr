@echo off
echo ============================================
echo  MTFC Compression Service Build Script
echo ============================================

where cmake >nul 2>&1 || (echo ERROR: cmake not found. Install CMake from https://cmake.org/download/ & exit /b 1)
where g++ >nul 2>&1 || (echo ERROR: g++ not found. Install MinGW-w64 and add it to PATH. & exit /b 1)

echo Found cmake and g++

if not exist build mkdir build
cd build

cmake .. -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 (echo. & echo CMake configure failed. & cd .. & exit /b 1)

cmake --build . --parallel
if errorlevel 1 (echo. & echo Build failed. & cd .. & exit /b 1)

copy mtfc_server.exe ..\ >nul 2>&1
copy libzstd.dll ..\ >nul 2>&1
cd ..

:: Copy MinGW runtime DLLs so the exe runs without PATH dependency
for /f "delims=" %%G in ('where g++') do set GPP_PATH=%%G
set MINGW_BIN=%GPP_PATH:\g++.exe=%
copy "%MINGW_BIN%\libgcc_s_seh-1.dll"  . >nul 2>&1
copy "%MINGW_BIN%\libstdc++-6.dll"     . >nul 2>&1
copy "%MINGW_BIN%\libwinpthread-1.dll" . >nul 2>&1

echo.
echo BUILD SUCCESSFUL!
echo Run: mtfc_server.exe --port=9000 --threads=8
