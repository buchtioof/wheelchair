#ifndef I2C_BUS_H
#define I2C_BUS_H

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_idf_version.h"

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0)
#include "driver/i2c_master.h"
#define I2C_BUS_USE_NEW_DRIVER 1
typedef i2c_master_dev_handle_t i2c_dev_ref_t;
#else
#include "driver/i2c.h"
#define I2C_BUS_USE_NEW_DRIVER 0
typedef uint8_t i2c_dev_ref_t;
#endif

/**
 * @brief Initialise le bus I2C0 partage (idempotent) et son mutex FreeRTOS.
 */
esp_err_t i2c_bus_init(void);

#if I2C_BUS_USE_NEW_DRIVER
/**
 * @brief Enregistre un peripherique sur le bus I2C0 partage avec scl_wait_us configurable.
 */
esp_err_t i2c_bus_add_device_ex(uint8_t addr,
                                uint32_t scl_speed_hz,
                                uint32_t scl_wait_us,
                                i2c_master_dev_handle_t *out_dev);

/**
 * @brief Enregistre un peripherique sur le bus I2C0 partage.
 */
esp_err_t i2c_bus_add_device(uint8_t addr, uint32_t scl_speed_hz, i2c_master_dev_handle_t *out_dev);
#endif

/**
 * @brief Ecrit des octets sur un peripherique I2C (protege par mutex).
 */
esp_err_t i2c_bus_write(i2c_dev_ref_t dev, const uint8_t *tx, size_t tx_len, int timeout_ms);

/**
 * @brief Lit des octets sur un peripherique I2C (protege par mutex).
 */
esp_err_t i2c_bus_read(i2c_dev_ref_t dev, uint8_t *rx, size_t rx_len, int timeout_ms);

/**
 * @brief Ecrit puis lit sur un peripherique I2C avec Repeated Start (protege par mutex).
 */
esp_err_t i2c_bus_write_read(i2c_dev_ref_t dev,
                             const uint8_t *tx, size_t tx_len,
                             uint8_t *rx, size_t rx_len,
                             int timeout_ms);

/**
 * @brief Ecrit, attend delay_us (sans lacher le mutex I2C), puis lit (protocole SCD30).
 */
esp_err_t i2c_bus_write_delay_read(i2c_dev_ref_t dev,
                                   const uint8_t *tx, size_t tx_len,
                                   uint8_t *rx, size_t rx_len,
                                   uint32_t delay_us,
                                   int timeout_ms);

/**
 * @brief Scanne le bus I2C0 (0x08..0x77) et journalise les adresses detectees.
 */
void i2c_bus_scan(void);

#endif /* I2C_BUS_H */
