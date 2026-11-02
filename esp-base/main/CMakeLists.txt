if(CONFIG_BABY_HEALTH_SENSOR_TVOC301)
    set(sensor_source "tvoc301.c")
else()
    set(sensor_source "air_quality_sensor.c")
endif()

idf_component_register(SRCS "hello_world_main.c" "ssd1306.c" ${sensor_source} "wifi_app.c" "prometheus_server.c" "network_monitor.c" "prometheus_push.c" "remote_write.c"
                       PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_uart spi_flash esp_wifi esp_event esp_netif nvs_flash esp_http_server esp_http_client mbedtls esp_timer esp_hw_support lwip
                       INCLUDE_DIRS ".")
