# Edit following lines to set component requirements (see docs)
idf_component_register(
    SRCS
        "app_main.c"
        "uart_read.c"
        "http_server.c"
        "imu_sensors.c"
        "history_storage.c"
        "fall_detection.c"
        "mqtt_client_task.c"
    INCLUDE_DIRS "include"
    EMBED_TXTFILES "web/index.html"
)
