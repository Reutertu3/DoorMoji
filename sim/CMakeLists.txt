# DoorMoji simulator: the firmware's protocol and renderer on the computer. A TCP socket replaces Bluetooth.
cmake_minimum_required(VERSION 3.16)
project(doormoji_sim C)
set(CMAKE_C_STANDARD 11)

include(FetchContent)
# The same LVGL version as main/idf_component.yml.
FetchContent_Declare(lvgl GIT_REPOSITORY https://github.com/lvgl/lvgl.git GIT_TAG v9.2.2 GIT_SHALLOW TRUE)
set(LV_CONF_PATH ${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h CACHE STRING "" FORCE)
set(LV_CONF_BUILD_DISABLE_EXAMPLES ON CACHE BOOL "" FORCE)
set(LV_CONF_BUILD_DISABLE_DEMOS ON CACHE BOOL "" FORCE)
set(LV_CONF_BUILD_DISABLE_THORVG_INTERNAL ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(lvgl)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
find_package(ZLIB REQUIRED)
target_include_directories(lvgl PUBLIC ${SDL2_INCLUDE_DIRS})

set(FW ${CMAKE_CURRENT_SOURCE_DIR}/../main)
include(${FW}/web/embed.cmake)
dm_embed_web_page(${CMAKE_CURRENT_BINARY_DIR}/web_page.c)
add_executable(doormoji-sim main.c host.c ${FW}/proto.c ${FW}/content.c ${FW}/menu.c ${FW}/pin.c ${FW}/web.c
               ${FW}/seq.c ${FW}/demo.c ${FW}/effect.c ${FW}/player.c ${FW}/preset.c ${FW}/calib.c
               ${CMAKE_CURRENT_BINARY_DIR}/web_page.c ${FW}/font_b612.c)
target_include_directories(doormoji-sim PRIVATE ${FW})
target_link_libraries(doormoji-sim lvgl ${SDL2_LIBRARIES} ZLIB::ZLIB m)

add_executable(proto-test test.c host.c ${FW}/proto.c ${FW}/pin.c ${FW}/web.c ${FW}/seq.c ${FW}/demo.c ${FW}/effect.c ${FW}/preset.c ${FW}/calib.c ${CMAKE_CURRENT_BINARY_DIR}/web_page.c
               ${FW}/font_b612.c)
target_include_directories(proto-test PRIVATE ${FW})
target_link_libraries(proto-test ZLIB::ZLIB m)
enable_testing()
add_test(NAME proto COMMAND proto-test)

add_executable(content-test content_test.c host.c ${FW}/proto.c ${FW}/content.c ${FW}/seq.c ${FW}/demo.c ${FW}/effect.c ${FW}/player.c
               ${FW}/font_b612.c)
target_include_directories(content-test PRIVATE ${FW})
target_link_libraries(content-test lvgl ${SDL2_LIBRARIES} ZLIB::ZLIB m)
add_test(NAME content COMMAND content-test)
