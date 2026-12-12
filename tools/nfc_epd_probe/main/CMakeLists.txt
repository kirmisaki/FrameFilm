idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES st25r3916_lib esp_timer esp_driver_gpio
)
