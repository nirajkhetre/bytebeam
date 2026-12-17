cmake_minimum_required(VERSION 3.16)
project(bytebeam_screen C)

# SIM=ON builds the desktop preview (SDL2 window); OFF builds for the Pi's framebuffer + touch.
option(SIM "Build the desktop preview window (SDL2)" OFF)

set(CMAKE_C_STANDARD 11)
include(FetchContent)

FetchContent_Declare(lvgl GIT_REPOSITORY https://github.com/lvgl/lvgl.git GIT_TAG v9.6.0 GIT_SHALLOW TRUE)
FetchContent_Declare(cjson GIT_REPOSITORY https://github.com/DaveGamble/cJSON.git GIT_TAG v1.7.19 GIT_SHALLOW TRUE)

# LVGL reads lv_conf.h from this folder; SIM switches its display/input drivers.
set(LV_CONF_PATH ${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h CACHE STRING "" FORCE)
set(LV_BUILD_CONF_PATH ${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h CACHE STRING "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(LV_CONF_BUILD_DISABLE_EXAMPLES ON CACHE BOOL "" FORCE)
set(LV_CONF_BUILD_DISABLE_DEMOS ON CACHE BOOL "" FORCE)
set(LV_CONF_BUILD_DISABLE_THORVG_INTERNAL ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(lvgl)

FetchContent_GetProperties(cjson)
if(NOT cjson_POPULATED)
  FetchContent_Populate(cjson)
endif()

add_executable(bytebeam-screen src/main.c src/ui.c src/ui_home.c src/ui_devices.c src/takeover.c src/data.c src/http.c
               ${cjson_SOURCE_DIR}/cJSON.c)
target_include_directories(bytebeam-screen PRIVATE src ${cjson_SOURCE_DIR})
target_link_libraries(bytebeam-screen PRIVATE lvgl)

find_package(Threads REQUIRED)
target_link_libraries(bytebeam-screen PRIVATE Threads::Threads m)

if(SIM)
  target_compile_definitions(bytebeam-screen PRIVATE BYTEBEAM_SIM=1)
  target_compile_definitions(lvgl PUBLIC BYTEBEAM_SIM=1)
  find_package(SDL2 REQUIRED CONFIG)
  target_link_libraries(lvgl PUBLIC SDL2::SDL2)   # not SDL2main: our own main() stays the entry point
endif()
if(WIN32)
  target_link_libraries(bytebeam-screen PRIVATE ws2_32)
endif()

# Icon font (Tabler Icons, MIT), loaded at run time by LVGL's TrueType renderer.
set(ICON_FONT ${CMAKE_BINARY_DIR}/tabler-icons.ttf)
if(NOT EXISTS ${ICON_FONT})
  file(DOWNLOAD https://cdn.jsdelivr.net/npm/@tabler/icons-webfont@3.52.0/dist/fonts/tabler-icons.ttf
       ${ICON_FONT} SHOW_PROGRESS STATUS dl)
  list(GET dl 0 dl_code)
  if(NOT dl_code EQUAL 0)
    file(REMOVE ${ICON_FONT})
    message(FATAL_ERROR "Could not download the icon font: ${dl}")
  endif()
endif()
target_compile_definitions(bytebeam-screen PRIVATE ICON_FONT_DEFAULT="${CMAKE_INSTALL_PREFIX}/share/bytebeam-screen/tabler-icons.ttf")

install(TARGETS bytebeam-screen RUNTIME DESTINATION bin)
install(FILES ${ICON_FONT} DESTINATION share/bytebeam-screen)
