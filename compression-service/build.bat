@echo off
echo ============================================
echo  MTFC Compression Service Build Script
echo ============================================

:: Check for cmake
where cmake >nul 2>&1
if %errorlevel% neq 0 (
    echo ERROR: cmake not found. Install CMake from https://cmake.org/download/
    exit /b 1
)

:: Check for cl.exe (MSVC) or g++
where cl >nul 2>&1
if %errorlevel% == 0 (
    echo Found MSVC compiler
    set COMPILER=MSVC
) else (
    where g++ >nul 2>&1
    if %errorlevel% == 0 (
        echo Found g++ compiler
        set COMPILER=GCC
    ) else (
        echo ERROR: No C++ compiler found. Install Visual Studio Build Tools or MinGW.
        exit /b 1
    )
)

:: Create build directory
if not exist build mkdir build
cd build

:: Configure
if "%COMPILER%"=="MSVC" (
    cmake .. -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release
    cmake --build . --config Release --parallel
    copy Release\mtfc_server.exe ..\ 2>nul
    copy Release\mtfc_server.exe ..\mtfc_server.exe 2>nul
) else (
    cmake .. -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
    cmake --build . --parallel
    copy mtfc_server.exe ..\
)

cd ..

if exist mtfc_server.exe (
    echo.
    echo BUILD SUCCESSFUL!
    echo Run: mtfc_server.exe --port=9000 --threads=8
) else (
    echo.
    echo Build may have failed, check output above.
)
