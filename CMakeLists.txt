cmake_minimum_required(VERSION 3.12)

set(PROJECT GOCart.64)

set(PICO_PLATFORM rp2350)

# set boards directory
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)

set(PICO_SDK_PATH /usr/share/pico-sdk)
include(${PICO_SDK_PATH}/pico_sdk_init.cmake)

project(${PROJECT} C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall")

# Debug
#set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g")

option(DEBUG "Enable shell and debug prints on UART" OFF)

# SPI slave on the EXT header (docs/spi_protocol.md): always in the release
# builds. In the debug ones it is an option, the debug UART is on the same pins
option(EXT_SPI "Debug build: SPI on the EXT header, shell on USB only" OFF)

# Initialize the SDK
pico_sdk_init()

# fetch elehobica/pico_fatfs
include(FetchContent)

set(PICO_FATFS_DIR ${CMAKE_SOURCE_DIR}/lib/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico)

FetchContent_Declare(
    pico_fatfs
    GIT_REPOSITORY https://github.com/carlk3/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico
    GIT_TAG main
    SOURCE_DIR ${PICO_FATFS_DIR}
)

FetchContent_MakeAvailable(pico_fatfs)

add_subdirectory(
    lib/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico/src
)

set(SOURCE_DIR ${CMAKE_SOURCE_DIR}/src)
set(HEADER_DIR ${CMAKE_SOURCE_DIR}/include)

file(GLOB SOURCES ${SOURCE_DIR}/*.cpp)
file(GLOB HEADERS ${HEADER_DIR}/*.h)
file(GLOB PIO ${SOURCE_DIR}/*.pio)

add_executable(${PROJECT} ${SOURCES} ${HEADERS})

if(DEBUG)
   add_compile_definitions(DEBUG)
   pico_enable_stdio_usb(${PROJECT} 1)
   if(NOT EXT_SPI)
      # enable uart output
      target_link_libraries(${PROJECT} pico_stdio_uart)
      pico_enable_stdio_uart(${PROJECT} 1)
   else()
      pico_enable_stdio_uart(${PROJECT} 0)
   endif()
endif()

if(EXT_SPI OR NOT DEBUG)
   target_compile_definitions(${PROJECT} PRIVATE EXT_SPI)
endif()

# malloc() returns NULL when the memory is not available, no panic: FatFs asks
# for up to 32K to clear a new directory cluster, then tries with less memory
target_compile_definitions(${PROJECT} PRIVATE PICO_MALLOC_PANIC=0)

pico_generate_pio_header(${PROJECT} ${PIO})

target_include_directories(${PROJECT} PRIVATE ${HEADER_DIR})

target_link_libraries(${PROJECT}
   pico_stdlib 
   pico_multicore
   hardware_flash
   hardware_dma
   hardware_spi
   hardware_pio
   no-OS-FatFS-SD-SDIO-SPI-RPi-Pico
)

# print statistics
target_link_options(${PROJECT_NAME} PRIVATE
    -Wl,--print-memory-usage
)

# create map/bin/hex file etc.
pico_add_extra_outputs(${PROJECT})

# C64 launcher (cc65, launcher/CMakeLists.txt): GOCART_LAUNCHER_BIN
add_subdirectory(launcher)

# firmware + launcher image: .bin (programmer) and .uf2 (BOOTSEL, needs
# uf2conv), made again when the firmware or the launcher changes
set(IMG_BIN ${CMAKE_BINARY_DIR}/${PROJECT}.img.bin)
set(IMG_UF2 ${CMAKE_BINARY_DIR}/${PROJECT}.img.uf2)
find_program(UF2CONV uf2conv)
if(UF2CONV)
   set(IMG_OUTPUTS ${IMG_BIN} ${IMG_UF2})
   set(IMG_UF2_COMMAND COMMAND ${UF2CONV} ${IMG_BIN} -o ${IMG_UF2} -b 0x10000000)
else()
   message(WARNING "uf2conv not found: only ${PROJECT}.img.bin is built")
   set(IMG_OUTPUTS ${IMG_BIN})
   set(IMG_UF2_COMMAND "")
endif()
add_custom_command(
   OUTPUT ${IMG_OUTPUTS}
   COMMAND ${CMAKE_COMMAND} -E cat
            ${CMAKE_BINARY_DIR}/${PROJECT}.bin
            ${GOCART_LAUNCHER_BIN}
            > ${IMG_BIN}
   ${IMG_UF2_COMMAND}
   DEPENDS ${PROJECT} launcher ${GOCART_LAUNCHER_BIN}
   COMMENT "Firmware image with launcher: ${PROJECT}.img.bin"
)
add_custom_target(image ALL DEPENDS ${IMG_OUTPUTS})
