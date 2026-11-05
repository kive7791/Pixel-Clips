idf_component_register(
    SRCS "main.cpp" "aquarium.cpp"
    INCLUDE_DIRS "." "third_party/ocellus"
    REQUIRES esp_driver_gpio esp_driver_spi esp_driver_i2c esp_lcd esp_timer
)

# Which board to build for: BOARD_169 (testing now) or BOARD_19 (final clip).
target_compile_definitions(${COMPONENT_LIB} PRIVATE BOARD_169)
