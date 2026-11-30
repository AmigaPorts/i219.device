# SPDX-License-Identifier: MPL-2.0
cmake_minimum_required(VERSION 3.14.0)
project(i219.device LANGUAGES C VERSION 1.0)

set(CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(CPM-init)

if(NOT TARGET pcie)
    CPMGetPackage(pcie.library)
endif()

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/install" CACHE PATH "Install path" FORCE)
endif()

get_verstring(VERSTRING)

add_library(hardware_i219info OBJECT src/hardware.c)
target_include_directories(hardware_i219info PUBLIC include/private)
target_link_libraries(hardware_i219info PUBLIC pcie)
target_compile_options(hardware_i219info PRIVATE -Os -m68040 -fomit-frame-pointer -ffreestanding -fno-builtin -Wall -Wextra -Werror)

add_executable(I219Info src/info.c)
target_link_libraries(I219Info PRIVATE hardware_i219info)
target_compile_options(I219Info PRIVATE -Os -m68040 -Wall -Wextra -Werror)
target_link_options(I219Info PRIVATE -m68040)
install(TARGETS I219Info RUNTIME DESTINATION Utilities)

add_executable(i219.device
    src/main.c
    src/beginio.c
    src/pcie.c
    src/transport.c
    src/unit.c
    src/sana.c
)

set_source_files_properties(src/beginio.c PROPERTIES
    COMPILE_OPTIONS "-fcall-saved-d1;-fcall-saved-a0;-fcall-saved-a1")

target_include_directories(i219.device PRIVATE include/private)
target_compile_definitions(i219.device PRIVATE
    VERSION_STRING="${VERSTRING}"
    LIBRARY_VERSION=${PROJECT_VERSION_MAJOR}
    LIBRARY_REVISION=${PROJECT_VERSION_MINOR}
    LIBRARY_NAME="${PROJECT_NAME}"
)
target_compile_options(i219.device PRIVATE -Os -m68040 -fomit-frame-pointer
    -ffreestanding -fno-builtin -fno-common -Wall -Wextra -Werror)
set_property(TARGET i219.device APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds")
target_link_options(i219.device PRIVATE -m68020 -nostdlib -nostartfiles -s
    "-Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds"
    "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/i219.device.map")
target_link_libraries(i219.device PRIVATE hardware_i219info pcie gcc)

check_rom(i219.device i219.device)
bin_to_header(i219.device)

add_project_info(
    "i219.device for AmigaOS 3.x"
    "marlon@amigadev.com (Marlon Beijer)"
    "driver/net"
    "m68k-amigaos"
)
add_aminet_readme_generator(i219.device "i219.device.readme")

install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/i219.device DESTINATION Devs/Networks)
install(FILES NetInterfaces/I219 DESTINATION Storage/NetInterfaces)
install(FILES README.md SOURCES.md LICENSE COPYING.BSD DESTINATION Documentation/i219.device)
