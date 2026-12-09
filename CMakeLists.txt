# CMakeList.txt : Top-level CMake project file, do global configuration
# and include sub-projects here.
#
cmake_minimum_required (VERSION 3.8)
project(filesync_solution VERSION 1.0.0)
cmake_policy(SET CMP0167 OLD)
message(STATUS PROJECT_VERSION::::::::::${PROJECT_VERSION})
add_compile_options(-D__USE_W32_SOCKETS -D_WIN32_WINNT=0x0601 -I/opt/boost)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
#set(CMAKE_PREFIX_PATH "/opt/openssl")
#set(CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")



if(CMAKE_HOST_SYSTEM_NAME MATCHES "Darwin")
if(${CMAKE_SYSTEM_NAME} MATCHES "iOS")
set(DEPENDENCY_SUFFIX iphoneos-arm64)
else()
set(DEPENDENCY_SUFFIX  macosx-x86_64)
endif()
set(Boost_DIR "$ENV{BOOST_ROOT}/${DEPENDENCY_SUFFIX}/lib/cmake/Boost-1.90.0")
set(boost_headers_DIR "$ENV{BOOST_ROOT}/${DEPENDENCY_SUFFIX}/lib/cmake/boost_headers-1.90.0")
endif()

find_package(Boost REQUIRED)

# Include sub-projects.
add_subdirectory("sqlite")
add_subdirectory ("core")
if(NOT ${CMAKE_SYSTEM_NAME} MATCHES "iOS")
add_subdirectory ("test")
add_subdirectory ("filesync")
endif()

# Header-only sync_engine library
add_library(sync_engine INTERFACE)
target_include_directories(sync_engine INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include ${Boost_INCLUDE_DIRS})
target_compile_features(sync_engine INTERFACE cxx_std_17)

if(NOT ${CMAKE_SYSTEM_NAME} MATCHES "iOS")
    add_executable(sync_engine_tests tests/DirectoryCommandsTest.cpp)
    target_link_libraries(sync_engine_tests PRIVATE sync_engine)
    target_include_directories(sync_engine_tests PRIVATE $ENV{BOOST_ROOT}/macosx-x86_64/include)

    enable_testing()
    add_test(NAME DirectoryCommandsTest COMMAND sync_engine_tests --log_level=test_suite)
endif()