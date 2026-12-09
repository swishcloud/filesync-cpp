# CMakeList.txt : CMake project for filesync, include source and define
# project specific logic here.
#
cmake_minimum_required(VERSION 3.8)
set(CORE_TARGET_NAME filesync-core)

# Restrict dependency lookups strictly to CMAKE_INSTALL_PREFIX
list(PREPEND CMAKE_PREFIX_PATH "${CMAKE_INSTALL_PREFIX}")
list(PREPEND CMAKE_FIND_ROOT_PATH "${CMAKE_INSTALL_PREFIX}")

# OpenSSL (strictly inside CMAKE_INSTALL_PREFIX; fail instead of falling back to system libs)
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

# Config-mode packages (strictly inside CMAKE_INSTALL_PREFIX)
find_package(Boost 1.75.0 REQUIRED CONFIG
    COMPONENTS date_time locale thread
    PATHS "${CMAKE_INSTALL_PREFIX}"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_package(nlohmann_json 3.2.0 REQUIRED CONFIG
    PATHS "${CMAKE_INSTALL_PREFIX}"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_package(bit7z REQUIRED CONFIG
    PATHS "${CMAKE_INSTALL_PREFIX}"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_package(COMMON REQUIRED CONFIG
    PATHS "${CMAKE_INSTALL_PREFIX}"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_package(TCP REQUIRED CONFIG
    PATHS "${CMAKE_INSTALL_PREFIX}"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_package(notorious 0.2.0 REQUIRED CONFIG
    PATHS "${CMAKE_INSTALL_PREFIX}"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_package(Commotion 0.1.1 REQUIRED CONFIG
    PATHS "${CMAKE_INSTALL_PREFIX}" "${CMAKE_INSTALL_PREFIX}/lib/cmake/COMMOTION"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_package(CURL REQUIRED CONFIG
    PATHS "${CMAKE_INSTALL_PREFIX}"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)

# System/SDK library (macOS/iOS libiconv, glibc on Linux)
find_package(Iconv REQUIRED)

add_compile_definitions("WIN32_LEAN_AND_MEAN")
# Add source to this project's executable.

if (NOT CMAKE_SYSTEM_NAME MATCHES "iOS")
    include(FetchContent)
    FetchContent_Declare(
        keychain
        GIT_REPOSITORY https://github.com/hrantzsch/keychain.git
        GIT_TAG v1.3.0
        EXCLUDE_FROM_ALL
        PATCH_COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_LIST_DIR}/patch_keychain.cmake"
    )
    FetchContent_MakeAvailable(keychain)
endif ()

add_library(7-zip INTERFACE IMPORTED)
add_library(common::common ALIAS COMMON::COMMON)
add_library(${CORE_TARGET_NAME} "filesync.cpp" "db_manager.cpp" "ChangeCommitter.cpp" "cfg.cpp" "internal.cpp" "server.cpp" "server2.cpp" "cmd.cpp" "cmd/LoginCMD.cpp" "cmd/SyncCMD.cpp" "file.cpp")
if (MSVC)
    add_compile_options("$<$<C_COMPILER_ID:MSVC>:/utf-8>" "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
    set(CMAKE_EXE_LINKER_FLAGS "")
endif ()
target_include_directories(${CORE_TARGET_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(${CORE_TARGET_NAME} PRIVATE
    COMMON::COMMON
    ThirdPartyLibrary::TCP
    Boost::headers
    Boost::boost
    Boost::date_time
    Boost::locale
    Boost::thread
    OpenSSL::SSL
    OpenSSL::Crypto
    nlohmann_json::nlohmann_json
    sqlite
    COMMOTION::core
    COMMOTION::server
    COMMOTION::client
    bit7z::bit7z
    Iconv::Iconv
)
if (NOT CMAKE_SYSTEM_NAME MATCHES "iOS")
    target_link_libraries(${CORE_TARGET_NAME} PRIVATE keychain CURL::libcurl)
endif ()
if (UNIX AND NOT APPLE)
    target_link_libraries(${CORE_TARGET_NAME} PRIVATE -pthread -ldl -lstdc++fs)
endif ()
message(STATUS "Boost_INCLUDE_DIRS=${Boost_INCLUDE_DIRS}")
target_include_directories(${CORE_TARGET_NAME} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> ${Boost_INCLUDE_DIRS} "${OPENSSL_INCLUDE_DIR}")
add_custom_target(ThidPartyBinaries
    COMMENT ("copying binaries")
    #COMMAND ${CMAKE_COMMAND} -E copy ${OPENSSL_BIN_DIR}"/libssl-3.dll" ${CMAKE_CURRENT_BINARY_DIR}
    #COMMAND ${CMAKE_COMMAND} -E copy ${OPENSSL_BIN_DIR}"/libcrypto-3.dll" ${CMAKE_CURRENT_BINARY_DIR}
    #COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}"/lib/sqlite3.dll" ${CMAKE_CURRENT_BINARY_DIR}
    COMMENT ("copied filesyncinaries.")
)
add_dependencies(${CORE_TARGET_NAME} ThidPartyBinaries)

set(EXPORT_TARGET_NAME ${CORE_TARGET_NAME}Targets)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
# ---- Install the library + headers ----
if (NOT CMAKE_SYSTEM_NAME MATCHES "iOS")
    install(TARGETS ${CORE_TARGET_NAME} keychain
        EXPORT ${EXPORT_TARGET_NAME}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
else ()
    install(TARGETS ${CORE_TARGET_NAME}
        EXPORT ${EXPORT_TARGET_NAME}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
endif ()
install(TARGETS sqlite
    EXPORT ${EXPORT_TARGET_NAME}
)

install(DIRECTORY include/filesync TYPE INCLUDE)

# ---- Exported targets file ----
install(EXPORT ${EXPORT_TARGET_NAME}
    FILE ${EXPORT_TARGET_NAME}.cmake
    NAMESPACE FILESYNC::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/${CORE_TARGET_NAME}
)

# ---- Config + version files ----
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/${CORE_TARGET_NAME}Config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/${CORE_TARGET_NAME}Config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/${CORE_TARGET_NAME}
)
message(STATUS PROJECT_VERSION::::::::::${PROJECT_VERSION})
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/${CORE_TARGET_NAME}ConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/${CORE_TARGET_NAME}Config.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/${CORE_TARGET_NAME}ConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/${CORE_TARGET_NAME}
)