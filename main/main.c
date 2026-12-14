#include <stdio.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"

// -------------------------
// CONFIGURATION DES BROCHES
// -------------------------

#define GAS_ADC_UNIT        ADC_UNIT_1
#define GAS_ADC_CHANNEL     ADC_CHANNEL_6   // GPIO 34 sur ESP32

#define BUZZER_PIN          GPIO_NUM_25

// -------------------------
// PARAMETRES DE DETECTION
// -------------------------

#define GAS_THRESHOLD       2000
#define MEASURE_PERIOD_MS   1000

// Mettre 1 pour un buzzer actif, 0 pour un module actif a l'etat bas.
#define BUZZER_ON           1
#define BUZZER_OFF          0

// -------------------------
// INITIALISATION PERIPHERIQUES
// -------------------------

static void buzzer_init(void)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BUZZER_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io_conf));
    gpio_set_level(BUZZER_PIN, BUZZER_OFF);
}

static adc_oneshot_unit_handle_t gas_adc_init(void)
{
    adc_oneshot_unit_handle_t adc_handle = NULL;
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = GAS_ADC_UNIT,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &adc_handle));

    adc_oneshot_chan_cfg_t chan_cfg = {
        .bitwidth = ADC_BITWIDTH_12,
        .atten = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_handle, GAS_ADC_CHANNEL, &chan_cfg));

    return adc_handle;
}

// -------------------------
// POINT D'ENTREE ESP-IDF
// -------------------------

void app_main(void)
{
    int gas_value = 0;

    buzzer_init();
    adc_oneshot_unit_handle_t adc_handle = gas_adc_init();

    printf("\n");
    printf("==============================\n");
    printf(" FAUTEUIL CONNECTE - MISSION 4\n");
    printf(" DETECTION DE GAZ\n");
    printf("==============================\n");

    // Bip de verification du buzzer au demarrage
    printf("Test buzzer (200 ms)...\n");
    gpio_set_level(BUZZER_PIN, BUZZER_ON);
    vTaskDelay(pdMS_TO_TICKS(200));
    gpio_set_level(BUZZER_PIN, BUZZER_OFF);
    printf("Initialisation terminee.\n");

    vTaskDelay(pdMS_TO_TICKS(1000));

    // -------------------------
    // BOUCLE PRINCIPALE (1 Hz)
    // -------------------------

    TickType_t last_wake_time = xTaskGetTickCount();

    while (1) {
        if (adc_oneshot_read(adc_handle, GAS_ADC_CHANNEL, &gas_value) != ESP_OK) {
            printf("Erreur lecture ADC gaz\n");
        }

        bool gas_alert = (gas_value > GAS_THRESHOLD);

        printf("\n");
        printf("------- CAPTEUR DE GAZ -------\n");
        printf("Valeur ADC : %d (seuil : %d)\n", gas_value, GAS_THRESHOLD);

        if (gas_alert) {
            gpio_set_level(BUZZER_PIN, BUZZER_ON);
            printf("!!! ALERTE GAZ !!!\n");
            printf("BUZZER ACTIVE\n");
        } else {
            gpio_set_level(BUZZER_PIN, BUZZER_OFF);
            printf("NIVEAU NORMAL\n");
        }

        printf("------------------------------\n");

        vTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(MEASURE_PERIOD_MS));
    }
}
