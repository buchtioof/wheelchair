#include "adc1_bus.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_idf_version.h"
#include "esp_log.h"

static const char *ADC1_TAG = "ADC1_BUS";

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0)
#define ADC1_BUS_ATTEN ADC_ATTEN_DB_12
#else
#define ADC1_BUS_ATTEN ADC_ATTEN_DB_11
#endif

static adc_oneshot_unit_handle_t s_adc1_handle = NULL;
static SemaphoreHandle_t s_adc1_mutex = NULL;

esp_err_t adc1_bus_init(void) {
    if (s_adc1_mutex == NULL) {
        s_adc1_mutex = xSemaphoreCreateMutex();
        if (s_adc1_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (s_adc1_handle != NULL) {
        return ESP_OK;
    }

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = ADC_UNIT_1,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };

    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &s_adc1_handle);
    if (err != ESP_OK) {
        ESP_LOGE(ADC1_TAG, "Echec init ADC_UNIT_1: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(ADC1_TAG, "ADC_UNIT_1 partage initialise.");
    return ESP_OK;
}

esp_err_t adc1_bus_config_channel(adc_channel_t channel) {
    esp_err_t err = adc1_bus_init();
    if (err != ESP_OK) {
        return err;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .bitwidth = ADC_BITWIDTH_12,
        .atten = ADC1_BUS_ATTEN,
    };

    if (s_adc1_mutex != NULL) {
        xSemaphoreTake(s_adc1_mutex, portMAX_DELAY);
    }
    err = adc_oneshot_config_channel(s_adc1_handle, channel, &chan_cfg);
    if (s_adc1_mutex != NULL) {
        xSemaphoreGive(s_adc1_mutex);
    }

    if (err != ESP_OK) {
        ESP_LOGE(ADC1_TAG, "Echec config canal ADC1 CH%d: %s", (int)channel, esp_err_to_name(err));
    }
    return err;
}

esp_err_t adc1_bus_read(adc_channel_t channel, int *out_raw) {
    if (out_raw == NULL || s_adc1_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_adc1_mutex != NULL && xSemaphoreTake(s_adc1_mutex, pdMS_TO_TICKS(10)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = adc_oneshot_read(s_adc1_handle, channel, out_raw);

    if (s_adc1_mutex != NULL) {
        xSemaphoreGive(s_adc1_mutex);
    }
    return err;
}
