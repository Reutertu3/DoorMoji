cmake_minimum_required(VERSION 3.16)

set(PROJECT_VER "0.2.7")  # the firmware version on the Status page; CHANGELOG.md
if(SDKCONFIG_DEFAULTS MATCHES "psram120")
    string(APPEND PROJECT_VER "-120mhz_ex")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(doormoji)


# DoorMoji Studio for the browser: `idf.py flash` writes it to the partition "studio" when its web build is in
# studio-web/ (or in the folder of DOORMOJI_STUDIO_WEB). README: "DoorMoji Studio in the browser".
set(studio_web "$ENV{DOORMOJI_STUDIO_WEB}")
if(NOT studio_web)
    set(studio_web ${CMAKE_SOURCE_DIR}/studio-web)
endif()
if(EXISTS ${studio_web}/index.html)
    file(GLOB studio_files ${studio_web}/*)
    add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/studio.bin
        COMMAND python ${CMAKE_SOURCE_DIR}/tools/studio_image.py ${studio_web} ${CMAKE_BINARY_DIR}/studio.bin
        DEPENDS ${studio_files} ${CMAKE_SOURCE_DIR}/tools/studio_image.py VERBATIM)
    add_custom_target(studio_image ALL DEPENDS ${CMAKE_BINARY_DIR}/studio.bin)
    esptool_py_flash_to_partition(flash "studio" ${CMAKE_BINARY_DIR}/studio.bin)
    add_dependencies(flash studio_image)
else()
    message(STATUS "DoorMoji Studio (web) not found in ${studio_web}: /studio/ stays empty")
endif()
