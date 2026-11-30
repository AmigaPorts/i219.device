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

add_library(hardware_i219info OBJECT src/hardware.c)
target_include_directories(hardware_i219info PUBLIC include/private)
target_link_libraries(hardware_i219info PUBLIC pcie)
target_compile_options(hardware_i219info PRIVATE -Os -m68040 -fomit-frame-pointer -ffreestanding -fno-builtin -Wall -Wextra -Werror)

add_executable(I219Info src/info.c)
target_link_libraries(I219Info PRIVATE hardware_i219info)
target_compile_options(I219Info PRIVATE -Os -m68040 -Wall -Wextra -Werror)
target_link_options(I219Info PRIVATE -m68040)
install(TARGETS I219Info RUNTIME DESTINATION Utilities)
install(FILES LICENSE README.md DESTINATION Documentation/i219.device)
