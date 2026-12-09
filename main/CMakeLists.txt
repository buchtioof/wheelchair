# Edit following lines to set component requirements (see docs)
idf_component_register(
    SRCS
        "app_main.c"
        "uart_read.c"
        "http_server.c"
        "imu_sensors.c"
        "i2c_bus.c"
        "adc1_bus.c"
        "history_storage.c"
        "fall_detection.c"
        "cardio_monitor.c"
        "comfort_lights.c"
    INCLUDE_DIRS "include"
    EMBED_TXTFILES "web/index.html"
)
