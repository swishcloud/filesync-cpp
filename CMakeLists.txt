# CMakeList.txt : Top-level CMake project file, do global configuration
# and include sub-projects here.
#
cmake_minimum_required(VERSION 3.8)
if(APPLE AND NOT CMAKE_OSX_SYSROOT)
  set(CMAKE_OSX_SYSROOT "macosx" CACHE STRING "" FORCE)
endif()
project(filesync_solution VERSION 1.0.0)
if (POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif ()
if (POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif ()
message(STATUS PROJECT_VERSION::::::::::${PROJECT_VERSION})
add_compile_options(-D__USE_W32_SOCKETS -D_WIN32_WINNT=0x0601)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Restrict dependency lookups strictly to CMAKE_INSTALL_PREFIX (inherited by all subdirectories)
list(PREPEND CMAKE_PREFIX_PATH "${CMAKE_INSTALL_PREFIX}")
list(PREPEND CMAKE_FIND_ROOT_PATH "${CMAKE_INSTALL_PREFIX}")

# OpenSSL (strictly inside CMAKE_INSTALL_PREFIX; fail instead of falling back to system libs)
unset(OPENSSL_INCLUDE_DIR)
unset(OPENSSL_CRYPTO_LIBRARY)
unset(OPENSSL_SSL_LIBRARY)
unset(OPENSSL_INCLUDE_DIR CACHE)
unset(OPENSSL_CRYPTO_LIBRARY CACHE)
unset(OPENSSL_SSL_LIBRARY CACHE)

set(OPENSSL_ROOT_DIR "${CMAKE_INSTALL_PREFIX}")
find_path(OPENSSL_INCLUDE_DIR
    NAMES openssl/ssl.h
    PATHS "${CMAKE_INSTALL_PREFIX}/include"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_library(OPENSSL_CRYPTO_LIBRARY
    NAMES crypto libcrypto
    PATHS "${CMAKE_INSTALL_PREFIX}/lib" "${CMAKE_INSTALL_PREFIX}/lib64"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_library(OPENSSL_SSL_LIBRARY
    NAMES ssl libssl
    PATHS "${CMAKE_INSTALL_PREFIX}/lib" "${CMAKE_INSTALL_PREFIX}/lib64"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
if (NOT OPENSSL_INCLUDE_DIR OR NOT OPENSSL_CRYPTO_LIBRARY OR NOT OPENSSL_SSL_LIBRARY)
    message(FATAL_ERROR
        "OpenSSL not found in CMAKE_INSTALL_PREFIX (${CMAKE_INSTALL_PREFIX}).\n"
        "  OPENSSL_INCLUDE_DIR=${OPENSSL_INCLUDE_DIR}\n"
        "  OPENSSL_CRYPTO_LIBRARY=${OPENSSL_CRYPTO_LIBRARY}\n"
        "  OPENSSL_SSL_LIBRARY=${OPENSSL_SSL_LIBRARY}"
    )
endif ()
find_package(OpenSSL REQUIRED)

# Boost (Config mode, strictly inside CMAKE_INSTALL_PREFIX; covers top-level and subdirectories)
find_package(Boost 1.75.0 REQUIRED CONFIG
    COMPONENTS date_time locale thread
    PATHS "${CMAKE_INSTALL_PREFIX}"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)

# Include sub-projects.
add_subdirectory("sqlite")
add_subdirectory("core")
if (NOT CMAKE_SYSTEM_NAME MATCHES "iOS")
    add_subdirectory("test")
    add_subdirectory("filesync")
endif ()

# Header-only sync_engine library
add_library(sync_engine INTERFACE)
target_include_directories(sync_engine INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include ${Boost_INCLUDE_DIRS})
target_link_libraries(sync_engine INTERFACE Boost::headers)
target_compile_features(sync_engine INTERFACE cxx_std_17)

if (NOT CMAKE_SYSTEM_NAME MATCHES "iOS")
    add_executable(sync_engine_tests tests/DirectoryCommandsTest.cpp)
    target_link_libraries(sync_engine_tests PRIVATE sync_engine)

    enable_testing()
    add_test(NAME DirectoryCommandsTest COMMAND sync_engine_tests --log_level=test_suite)
endif ()