file(READ "CMakeLists.txt" CONTENT)
string(REPLACE "\"include\"" "\"$<BUILD_INTERFACE:\${CMAKE_CURRENT_SOURCE_DIR}/include>\"" CONTENT "${CONTENT}")
file(WRITE "CMakeLists.txt" "${CONTENT}")
