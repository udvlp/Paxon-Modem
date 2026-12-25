# 6PACK firmware of the Quansheng UV-K5 V1. Build with build.ps1, see docs/BAUEN.md.
cmake_minimum_required(VERSION 3.22)
project(uvk5v1-6pack C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(NAME uvk5v1-6pack)
# What does not depend on the hardware is shared with the UV-K5 V3
set(V3 ${CMAKE_SOURCE_DIR}/../UV-K5-V3/src)

add_executable(${NAME}
    ${V3}/modem/hdlc.c
    ${V3}/modem/tnc.c
    ${V3}/modem/backup.c
    ${V3}/drv/font.c
    src/drv/startup.c
    src/drv/hw.c
    src/drv/bk4819.c
    src/drv/eeprom.c
    src/drv/lcd.c
    src/drv/keys.c
    src/drv/serial.c
    src/app/settings.c
    src/app/fx25.c
    src/app/radio.c
    src/app/ui.c
    src/app/main.c
)
# src/drv first: V3/drv is there for font.h only
target_include_directories(${NAME} PRIVATE src/drv src/app ${V3}/modem)
target_include_directories(${NAME} SYSTEM PRIVATE vendor/bsp vendor/cmsis)
target_compile_definitions(${NAME} PRIVATE
    ARMCM0
    FIRMWARE_VERSION="1.5" # also in build.ps1 (packed image) and docs/BEDIENUNG.md
    VERSION_TEXT="UV-K5-V1 6PACK 1.5"
    BACKUP_NAME="UV-K5-V1 1.5"
    # nothing can hold the host back: all it sends in one go (8 KB) has to fit
    TXQ_SIZE=8192u
)
target_compile_options(${NAME} PRIVATE -Wall -Wextra -Wshadow -Wstack-usage=512 -fno-common)

# What runs with every bit
set_source_files_properties(${V3}/modem/hdlc.c src/app/fx25.c src/app/radio.c src/drv/bk4819.c
    PROPERTIES COMPILE_OPTIONS "-O2")
set_source_files_properties(src/drv/lcd.c PROPERTIES INCLUDE_DIRECTORIES ${V3}/drv/)

set(LD ${CMAKE_SOURCE_DIR}/cmake/dp32g030.ld)
target_link_options(${NAME} PRIVATE -T${LD} -Wl,-Map=${NAME}.map -nostartfiles
    -Wl,--fatal-warnings -Wl,--no-warn-rwx-segments)
set_target_properties(${NAME} PROPERTIES SUFFIX .elf LINK_DEPENDS ${LD})

add_custom_command(TARGET ${NAME} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary ${NAME}.elf ${NAME}.bin
    COMMAND ${CMAKE_SIZE} ${NAME}.elf
    BYPRODUCTS ${NAME}.bin
)
