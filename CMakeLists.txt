# CMakeList.txt : Top-level CMake project file, do global configuration
# and include sub-projects here.
#
cmake_minimum_required(VERSION 3.8)
project(filesync_solution VERSION 1.0.0)
if (POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif ()
message(STATUS PROJECT_VERSION::::::::::${PROJECT_VERSION})
add_compile_options(-D__USE_W32_SOCKETS -D_WIN32_WINNT=0x0601)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Restrict dependency lookups strictly to CMAKE_INSTALL_PREFIX
list(PREPEND CMAKE_PREFIX_PATH "${CMAKE_INSTALL_PREFIX}")
list(PREPEND CMAKE_FIND_ROOT_PATH "${CMAKE_INSTALL_PREFIX}")

# Boost (Config mode, strictly inside CMAKE_INSTALL_PREFIX)
find_package(Boost REQUIRED CONFIG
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