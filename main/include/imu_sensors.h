#ifndef IMU_SENSORS_H
#define IMU_SENSORS_H

#include <stdint.h>
#include "esp_err.h"

typedef struct {
    float x; /* m/s^2 */
    float y; /* m/s^2 */
    float z; /* m/s^2 */
} imu_accel_t;

typedef struct {
    float x; /* rad/s */
    float y; /* rad/s */
    float z; /* rad/s */
} imu_gyro_t;

/**
 * @brief Initialise le bus I2C (si necessaire) et configure les capteurs
 *        FXOS8700 (accelerometre +/-8G) et FXAS21002C (gyroscope +/-250 dps).
 *
 * Peut etre appelee plusieurs fois en cas de reessai apres un echec initial.
 */
esp_err_t imu_sensors_init(void);

/**
 * @brief Lit l'acceleration (m/s^2) sur le FXOS8700 et la vitesse angulaire
 *        (rad/s) sur le FXAS21002C.
 */
esp_err_t imu_sensors_read(imu_accel_t *accel, imu_gyro_t *gyro);

/**
 * @brief Convertit 6 octets bruts (OUT_X_MSB..OUT_Z_LSB) du FXOS8700 en m/s^2 (plage +/-8G).
 */
void imu_fxos8700_decode_accel_8g(const uint8_t raw[6], imu_accel_t *accel);

/**
 * @brief Convertit 6 octets bruts (OUT_X_MSB..OUT_Z_LSB) du FXAS21002C en rad/s (plage +/-250 dps).
 */
void imu_fxas21002c_decode_gyro_250dps(const uint8_t raw[6], imu_gyro_t *gyro);

#endif /* IMU_SENSORS_H */
