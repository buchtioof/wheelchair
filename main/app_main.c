#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "app_main.h"

static const char *MAIN_TAG = "Main";

void app_main(void) {
    /* Configuration de la broche GPIO pour la LED de fix GPS */
    gpio_reset_pin(LED_GPIO);
    gpio_set_direction(LED_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(LED_GPIO, 0); /* Eteinte par defaut */

    /* Initialisation du bus I2C partage (IMU + MLX90614 + SCD30) */
    ESP_ERROR_CHECK(i2c_bus_init());

    /* Initialisation de l'ADC1 partage (KY-039 pouls + Grove Light Sensor) */
    ESP_ERROR_CHECK(adc1_bus_init());

    /* Initialisation du stockage NVS pour l'historique des chutes */
    history_storage_init();

    /* Initialisation de la detection de chute (LED rouge + buzzer + session) */
    ESP_ERROR_CHECK(fall_detection_init());

    /* Initialisation du module cardio / temperature */
    ESP_ERROR_CHECK(cardio_monitor_init());

    /* Initialisation du module confort (SCD30) & eclairage (Grove + LEDs) */
    ESP_ERROR_CHECK(comfort_lights_init());

    /* Demarrage immediat de la surveillance IMU, cardio, confort/eclairage et console ('r', 'f', 'm')
     * (fonctionne meme sans connexion Wi-Fi) */
    xTaskCreate(fall_detection_task, "fall_detection", 6144, NULL, 8, NULL);
    xTaskCreate(cardio_monitor_task, "cardio_monitor", 4096, NULL, 4, NULL);
    xTaskCreate(comfort_lights_task, "comfort_lights", 4096, NULL, 4, NULL);
    xTaskCreate(serial_cmd_task, "serial_cmd", 3072, NULL, 2, NULL);

    /* Configuration UART1 pour le module GPS */
    const uart_config_t uart_config = {
        .baud_rate = GPS_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE
    };

    /* Connexion Wi-Fi et surveillance de reconnexion */
    wifi_init_sta();
    start_wifi_monitor();

    /* Installation et configuration du driver UART GPS */
    uart_driver_install(UART_NUM_1, BUF_SIZE * 2, 0, 0, NULL, 0);
    uart_param_config(UART_NUM_1, &uart_config);
    uart_set_pin(UART_NUM_1, TXD2, RXD2, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    ESP_LOGI(MAIN_TAG, "UART initialised");

    /* Demarrage des taches GPS et serveur HTTP unifie */
    xTaskCreate(uart_task, "uart_task", 4096, NULL, 10, NULL);
    xTaskCreate(start_http_server, "start_http_server", 4096, NULL, 5, NULL);
}