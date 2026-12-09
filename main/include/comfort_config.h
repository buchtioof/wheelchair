#ifndef COMFORT_CONFIG_H
#define COMFORT_CONFIG_H

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

/* ============================================================================
 * Brochage materiel - Mission 5 : Confort (SCD30) & Eclairage (Grove + LEDs)
 * (Bus I2C0 partage sur GPIO 21 / 22 avec IMU et MLX90614)
 * ============================================================================ */

#define COMFORT_LED_PHARES_GPIO         GPIO_NUM_19     /* LED blanche (phares avant, fixe) */
#define COMFORT_LED_ARRIERE_GPIO        GPIO_NUM_23     /* LED rouge (feu arriere, clignotant) */
#define COMFORT_LDR_ADC_CHANNEL         ADC_CHANNEL_3   /* GPIO 39 / VN (Grove Light Sensor SIG) */

/* Capteur Sensirion SCD30 sur bus I2C0 partage */
#define SCD30_I2C_ADDR                  0x61
#define SCD30_I2C_FREQ_HZ               50000           /* 50 kHz recommande par Sensirion */
#define SCD30_I2C_SCL_WAIT_US           30000           /* Support clock stretching SCD30 */
#define SCD30_I2C_TIMEOUT_MS            200

/* ============================================================================
 * Seuils et temporisations (issus de prototype code.cpp)
 * ============================================================================ */

#define COMFORT_SEUIL_CHALEUR_C         30.0f
#define COMFORT_SEUIL_FROID_C           16.0f

#define COMFORT_SEUIL_ALLUMAGE_SOMBRE   350
#define COMFORT_SEUIL_EXTINCTION_CLAIR  500

#define COMFORT_DELAI_ALLUMAGE_MS       2000U           /* Confirmation obscurite : 2 s */
#define COMFORT_INTERVALLE_MESURE_MS    10000U          /* Diagnostic climatique : 10 s */
#define COMFORT_INTERVALLE_CLIGNOT_MS   500U            /* Clignotement feu arriere : 0,5 s */
#define COMFORT_INTERVALLE_LOG_LDR_MS   1000U           /* Journal luminosite : 1 s */

#endif /* COMFORT_CONFIG_H */
