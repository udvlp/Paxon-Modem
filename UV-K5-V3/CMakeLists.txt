# 6PACK firmware of the Quansheng UV-K5 V3. Build with build.ps1, see docs/BAUEN.md.
cmake_minimum_required(VERSION 3.22)
project(uvk5v3-6pack C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(NAME uvk5v3-6pack)

# The code of others: warnings of theirs stay out of the way
add_library(vendor OBJECT
    vendor/core/startup_py32f071xx.s
    vendor/core/system_py32f071.c
    vendor/ll/Src/py32f071_ll_gpio.c
    vendor/ll/Src/py32f071_ll_spi.c
    vendor/ll/Src/py32f071_ll_rcc.c
    vendor/cherryusb/core/usbd_core.c
    vendor/cherryusb/class/cdc/usbd_cdc.c
    src/drv/usb_dc.c
)
target_include_directories(vendor SYSTEM PUBLIC
    vendor/cmsis/Device
    vendor/cmsis/Include
    vendor/ll/Inc
    vendor/cherryusb/core
    vendor/cherryusb/common
    vendor/cherryusb/class/cdc
    vendor/cherryusb/port
)
target_include_directories(vendor PUBLIC src/drv)
target_compile_definitions(vendor PUBLIC PY32F071xB USE_FULL_LL_DRIVER)
target_compile_options(vendor PRIVATE $<$<COMPILE_LANGUAGE:C>:-w>)

add_executable(${NAME}
    src/modem/hdlc.c
    src/modem/demod.c
    src/modem/tnc.c
    src/modem/backup.c
    src/drv/hw.c
    src/drv/bk4829.c
    src/drv/flash.c
    src/drv/lcd.c
    src/drv/font.c
    src/drv/keys.c
    src/drv/usb.c
    src/drv/serial.c
    src/app/settings.c
    src/app/radio.c
    src/app/ui.c
    src/app/main.c
)
target_include_directories(${NAME} PRIVATE src/modem src/drv src/app)
target_compile_options(${NAME} PRIVATE -Wall -Wextra -Wshadow -Wstack-usage=512 -fno-common)
target_link_libraries(${NAME} PRIVATE vendor)
target_compile_definitions(${NAME} PRIVATE MEASUREMENTS)

# What runs with every sample or bit
set_source_files_properties(src/modem/hdlc.c src/app/radio.c src/drv/bk4829.c
    PROPERTIES COMPILE_OPTIONS "-O2")
# The filters take most of the time: 55 instead of 72 % of it with AFSK, for 3 KB of flash
set_source_files_properties(src/modem/demod.c PROPERTIES COMPILE_OPTIONS "-O3")

set(LD ${CMAKE_SOURCE_DIR}/cmake/py32f071xb.ld)
target_link_options(${NAME} PRIVATE -T${LD} -Wl,-Map=${NAME}.map 
    -Wl,--fatal-warnings -Wl,--no-warn-rwx-segments)
set_target_properties(${NAME} PROPERTIES SUFFIX .elf LINK_DEPENDS ${LD})

add_custom_command(TARGET ${NAME} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary ${NAME}.elf ${NAME}.bin
    COMMAND ${CMAKE_SIZE} ${NAME}.elf
    BYPRODUCTS ${NAME}.bin
)
