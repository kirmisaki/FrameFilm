set(srcs "src/sys_init.c"
         "src/sys_com.c"
         "src/sys_hw.c"
         )

set(public_include "inc")

set(requires film_hal film_service esp_psram spi_flash esp_hw_support)

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS ${public_include}
                       REQUIRES ${requires}
                      )