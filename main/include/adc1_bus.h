#ifndef ADC1_BUS_H
#define ADC1_BUS_H

#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"

/**
 * @brief Initialise l'unite ADC_UNIT_1 partagee (idempotent) et son mutex FreeRTOS.
 */
esp_err_t adc1_bus_init(void);

/**
 * @brief Configure un canal sur ADC_UNIT_1 (12 bits, pleine echelle 3,3 V).
 */
esp_err_t adc1_bus_config_channel(adc_channel_t channel);

/**
 * @brief Lit une valeur brute 12 bits (0..4095) sur un canal ADC1 (protege par mutex).
 */
esp_err_t adc1_bus_read(adc_channel_t channel, int *out_raw);

#endif /* ADC1_BUS_H */
