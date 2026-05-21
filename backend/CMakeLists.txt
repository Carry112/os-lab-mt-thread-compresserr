cmake_minimum_required(VERSION 3.16)
project(mtfc_server CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Aggressive optimizations
if(MSVC)
    add_compile_options(/O2 /GL /arch:AVX2 /fp:fast /W3)
    add_link_options(/LTCG)
else()
    add_compile_options(-O3 -march=native -funroll-loops -ffast-math -Wall -Wextra)
endif()

add_executable(mtfc_server main.cpp)

# ---- zstd --------------------------------------------------------
# Prefer a system/vcpkg install; fall back to the vendored win64 package.
set(ZSTD_VENDOR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor/zstd/zstd-v1.5.7-win64")

find_package(zstd CONFIG QUIET)
if(zstd_FOUND)
    if(TARGET zstd::libzstd_shared)
        target_link_libraries(mtfc_server zstd::libzstd_shared)
    elseif(TARGET zstd::libzstd_static)
        target_link_libraries(mtfc_server zstd::libzstd_static)
    else()
        target_link_libraries(mtfc_server zstd::libzstd)
    endif()
elseif(EXISTS "${ZSTD_VENDOR_DIR}/include/zstd.h")
    message(STATUS "Using vendored zstd from ${ZSTD_VENDOR_DIR}")
    target_include_directories(mtfc_server PRIVATE "${ZSTD_VENDOR_DIR}/include")

    if(MINGW OR (CMAKE_CXX_COMPILER_ID MATCHES "GNU" AND WIN32))
        # MinGW: link against the DLL import library
        target_link_libraries(mtfc_server "${ZSTD_VENDOR_DIR}/dll/libzstd.dll.a")
        # Copy DLL next to the executable so it can be found at runtime
        add_custom_command(TARGET mtfc_server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ZSTD_VENDOR_DIR}/dll/libzstd.dll"
                "$<TARGET_FILE_DIR:mtfc_server>/libzstd.dll"
            COMMENT "Copying libzstd.dll to output directory")
    elseif(MSVC)
        target_link_libraries(mtfc_server "${ZSTD_VENDOR_DIR}/static/libzstd_static.lib")
    else()
        target_link_libraries(mtfc_server "${ZSTD_VENDOR_DIR}/dll/libzstd.dll.a")
    endif()
else()
    message(FATAL_ERROR "zstd not found. Run build.bat — it sets up the vendored copy automatically.")
endif()
# ------------------------------------------------------------------

if(WIN32)
    target_link_libraries(mtfc_server ws2_32)
endif()

if(UNIX AND NOT APPLE)
    target_link_libraries(mtfc_server pthread)
endif()

target_include_directories(mtfc_server PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
