cmake_minimum_required(VERSION 3.15)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(pico_sdk_import.cmake)

project(321_audio_recorder)

set(PICO_BOARD pico)
set(PICO_PLATFORM rp2040)

pico_sdk_init()

add_compile_options(-Wall)


# libs лежит вне папки проекта: второй аргумент задаёт каталог сборки
add_subdirectory(../libs ${CMAKE_BINARY_DIR}/libs)
# выключатель профилирования: 0 — вызовов секундомеров в образе нет
target_compile_definitions(profiling PUBLIC
    PROFILING_ENABLED=1
)

###################################################################
target_include_directories(device PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

######################### PLATFORM ################################
add_library(platform STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/platform.c
)
target_include_directories(platform PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(platform PRIVATE
    pico_stdlib
    hardware_adc
    hardware_dma
    hardware_pwm
)

########################## LOGIC ##################################
add_library(logic STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/logic/api/api.c
    ${CMAKE_CURRENT_SOURCE_DIR}/logic/api/api-callbacks.c
    ${CMAKE_CURRENT_SOURCE_DIR}/logic/button-task/button-task.c
    ${CMAKE_CURRENT_SOURCE_DIR}/logic/led-task/led-task.c
    ${CMAKE_CURRENT_SOURCE_DIR}/logic/pi-task/pi-task.c
    ${CMAKE_CURRENT_SOURCE_DIR}/logic/telemetry-task/telemetry-task.c
    ${CMAKE_CURRENT_SOURCE_DIR}/logic/block-task/block-task.c
    ${CMAKE_CURRENT_SOURCE_DIR}/logic/stream-task/stream-task.c
)
target_include_directories(logic PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/logic
)
target_link_libraries(logic PUBLIC
    stdio-text-protocol
)
target_link_libraries(logic PRIVATE
    device
    logging
    profiling
    systime
    platform
)

########################## PROJECT #################################

add_executable(${PROJECT_NAME}
    ${CMAKE_CURRENT_SOURCE_DIR}/main.c
)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(${PROJECT_NAME}
    logging
    profiling
    platform
    logic
    pico_stdlib
)

#####################################################################
pico_enable_stdio_usb(${PROJECT_NAME} 1)
pico_enable_stdio_uart(${PROJECT_NAME} 0)
pico_add_extra_outputs(${PROJECT_NAME})
