#ifndef FALL_DETECTION_H
#define FALL_DETECTION_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "imu_sensors.h"

typedef struct {
    float angle_deg;
    float angle_lateral_deg;
    float acceleration_g;
    float rotation_dps;
    bool alerte_active;
    const char *etat; /* "normal", "avertissement", "chute", "chute_laterale", "chute_avant_arriere" */
} fall_telemetry_t;

/**
 * @brief Initialise la signalisation locale (LED rouge GPIO 26 + buzzer PWM GPIO 25),
 *        genere l'identifiant de session et prepare les structures de detection.
 */
esp_err_t fall_detection_init(void);

/**
 * @brief Retourne l'identifiant de session hexadecimale (8 caracteres).
 */
const char *fall_detection_get_session(void);

/**
 * @brief Copie de maniere thread-safe les donnees courantes pour l'API /api/data.
 */
void fall_detection_get_snapshot(fall_telemetry_t *out);

/**
 * @brief Traite un echantillon accelerometre + gyroscope a l'instant now_ms.
 */
void fall_detection_process_sample(const imu_accel_t *accel, const imu_gyro_t *gyro, uint32_t now_ms);

/**
 * @brief Rearme manuellement une alerte active (commande 'r' sur le moniteur serie).
 */
bool fall_detection_manual_rearm(void);

/**
 * @brief Tache FreeRTOS principale de surveillance IMU et detection de chute.
 */
void fall_detection_task(void *pvParameters);

/**
 * @brief Tache FreeRTOS ecoutant la commande 'r' sur la console serie pour le rearmement manuel.
 */
void serial_cmd_task(void *pvParameters);

#endif /* FALL_DETECTION_H */
