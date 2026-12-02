#ifndef CARDIO_CONFIG_H
#define CARDIO_CONFIG_H

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

/* ============================================================================
 * Brochage materiel - Surveillance cardio / temperature
 * (Bus I2C0 partage sur GPIO 21 / 22 avec les capteurs IMU)
 * ============================================================================ */

#define CARDIO_PULSE_ADC_UNIT       ADC_UNIT_1
#define CARDIO_PULSE_ADC_CHANNEL    ADC_CHANNEL_6   /* GPIO 34 (entree analogique KY-039) */
#define CARDIO_ONEWIRE_GPIO         GPIO_NUM_32     /* DS18B20 DATA (secours 1-Wire) */

/* Adresses I2C sur le bus I2C0 partage (100 kHz) */
#define MLX90614_I2C_ADDR           0x5A
#define CARDIO_I2C_FREQ_HZ          100000
#define CARDIO_I2C_TIMEOUT_MS       100

/* ============================================================================
 * Reglages de precision et seuils par defaut (issus du sketch Arduino)
 * ============================================================================ */

#define CARDIO_SEUIL_POULS_MIN      8.0f    /* Seuil apres suppression bruit 50/100 Hz */
#define CARDIO_SEUIL_PRESENCE_TEMP  25.5f   /* Detection de presence peau */
#define CARDIO_TEMP_PEAU_REF        30.2f   /* Reference peau MLX_Obj sur peau normale */
#define CARDIO_COEFF_CORP           0.65f   /* Conversion peau -> corps */

#define CARDIO_DELAI_DIAG_MS        1000U   /* Rafraichissement diag serie : 1 s */
#define CARDIO_CONFIRM_MS           5000U   /* 5 s d'anomalie continue avant alerte */
#define CARDIO_TEMP_SCAN_MS         250U    /* Lecture temperature toutes les 250 ms */

/* Seuils medicaux par defaut (stockes en RAM, modifiables via /api/seuils) */
#define CARDIO_DEFAULT_POULS_MIN    50
#define CARDIO_DEFAULT_POULS_MAX    120
#define CARDIO_DEFAULT_TEMP_MIN     35.0f
#define CARDIO_DEFAULT_TEMP_MAX     38.0f

#endif /* CARDIO_CONFIG_H */
