add_library(device STATIC
    src/device.c
)

target_include_directories(device PUBLIC
    include
)

target_include_directories(device PRIVATE
    #${CMAKE_CURRENT_SOURCE_DIR}/../../411-i2c-spi
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(device PRIVATE
    pico_stdlib
    pico_unique_id
)

target_compile_definitions(device PRIVATE
    DEVICE_BOARD="${PICO_BOARD}"
)