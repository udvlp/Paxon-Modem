# The hardware-independent part of the firmware on the computer.
cmake_minimum_required(VERSION 3.22)
project(uvk5v3_host_tests C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(MODEM ${CMAKE_CURRENT_SOURCE_DIR}/../../src/modem)
add_executable(test_modem test_modem.c ${MODEM}/hdlc.c ${MODEM}/demod.c)
target_include_directories(test_modem PRIVATE ${MODEM})
if(MSVC)
    target_compile_options(test_modem PRIVATE /W4 /wd4244 /wd4127)
    target_compile_definitions(test_modem PRIVATE _CRT_SECURE_NO_WARNINGS)
    # the arrays of the channel model
    target_link_options(test_modem PRIVATE /STACK:8388608)
else()
    target_compile_options(test_modem PRIVATE -Wall -Wextra)
    target_link_libraries(test_modem PRIVATE m)
endif()

enable_testing()
add_test(NAME modem COMMAND test_modem)
