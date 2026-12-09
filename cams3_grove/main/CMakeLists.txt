# ESP-IDF 5.1.4 で作る（純正ファームと同じ版。esp32-camera は純正同梱の components/esp32-camera）
idf_component_register(SRCS "main.c" INCLUDE_DIRS "."
                       PRIV_REQUIRES driver esp_timer esp_rom esp32-camera)
