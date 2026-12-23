if(CONFIG_BABY_HEALTH_SENSOR_TVOC301)
    set(sensor_source "tvoc301.c")
else()
    set(sensor_source "air_quality_sensor.c")
endif()

if(CONFIG_BABY_HEALTH_TRANSPORT_BLE)
    set(transport_sources "ble_payload.c" "ble_reporter.c")
else()
    set(transport_sources "wifi_app.c" "prometheus_server.c" "prometheus_push.c" "remote_write.c")
    if(CONFIG_BABY_HEALTH_NETWORK_MONITOR_ENABLED)
        list(APPEND transport_sources "network_monitor.c")
    endif()
endif()

idf_component_register(SRCS "hello_world_main.c" "ssd1306.c" ${sensor_source} "climate_compensation.c" ${transport_sources}
                       PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_uart spi_flash bt esp_wifi esp_event esp_netif nvs_flash esp_http_server esp_http_client mbedtls esp_timer esp_hw_support esp_pm lwip
                       INCLUDE_DIRS ".")
