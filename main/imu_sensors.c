#include "imu_sensors.h"
#include "fall_config.h"

#include <stdbool.h>
#include <stddef.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_idf_version.h"
#include "esp_log.h"

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0)
#include "driver/i2c_master.h"
#define IMU_USE_NEW_I2C_DRIVER 1
#else
#include "driver/i2c.h"
#define IMU_USE_NEW_I2C_DRIVER 0
#endif

static const char *IMU_TAG = "IMU";

/* Constantes FXOS8700 */
#define FXOS8700_WHO_AM_I_VAL           0xC7
#define FXOS8700_REG_OUT_X_MSB          0x01
#define FXOS8700_REG_WHO_AM_I           0x0D
#define FXOS8700_REG_XYZ_DATA_CFG       0x0E
#define FXOS8700_REG_CTRL_REG1          0x2A
#define FXOS8700_REG_CTRL_REG2          0x2B
#define FXOS8700_REG_MCTRL_REG1         0x5B
#define FXOS8700_REG_MCTRL_REG2         0x5C

#define FXOS8700_ACCEL_RANGE_8G         0x02
#define FXOS8700_ACCEL_MG_LSB_8G        0.000976f
#define SENSORS_GRAVITY_STANDARD        9.80665f

/* Constantes FXAS21002C */
#define FXAS21002C_WHO_AM_I_VAL         0xD7
#define FXAS21002C_REG_OUT_X_MSB        0x01
#define FXAS21002C_REG_WHO_AM_I         0x0C
#define FXAS21002C_REG_CTRL_REG0        0x0D
#define FXAS21002C_REG_CTRL_REG1        0x13

#define FXAS21002C_RANGE_250DPS_CFG     0x03
#define FXAS21002C_SENSITIVITY_250DPS   0.0078125f
#define DEG_TO_RAD                      0.01745329251994329577f

static bool s_bus_initialized = false;

#if IMU_USE_NEW_I2C_DRIVER
static i2c_master_bus_handle_t s_bus_handle = NULL;
static i2c_master_dev_handle_t s_accel_dev = NULL;
static i2c_master_dev_handle_t s_gyro_dev = NULL;

static esp_err_t i2c_bus_setup(void) {
    if (s_bus_initialized) {
        return ESP_OK;
    }

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = IMU_I2C_PORT,
        .sda_io_num = IMU_I2C_SDA_GPIO,
        .scl_io_num = IMU_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };

    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus_handle);
    if (err != ESP_OK) {
        ESP_LOGE(IMU_TAG, "Echec creation bus I2C: %s", esp_err_to_name(err));
        return err;
    }

    i2c_device_config_t accel_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = FXOS8700_I2C_ADDR,
        .scl_speed_hz = IMU_I2C_FREQ_HZ,
    };
    err = i2c_master_bus_add_device(s_bus_handle, &accel_cfg, &s_accel_dev);
    if (err != ESP_OK) {
        ESP_LOGE(IMU_TAG, "Echec ajout FXOS8700 sur I2C: %s", esp_err_to_name(err));
        return err;
    }

    i2c_device_config_t gyro_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = FXAS21002C_I2C_ADDR,
        .scl_speed_hz = IMU_I2C_FREQ_HZ,
    };
    err = i2c_master_bus_add_device(s_bus_handle, &gyro_cfg, &s_gyro_dev);
    if (err != ESP_OK) {
        ESP_LOGE(IMU_TAG, "Echec ajout FXAS21002C sur I2C: %s", esp_err_to_name(err));
        return err;
    }

    s_bus_initialized = true;
    return ESP_OK;
}

static esp_err_t i2c_write_reg(uint8_t dev_addr, uint8_t reg, uint8_t val) {
    i2c_master_dev_handle_t dev = (dev_addr == FXOS8700_I2C_ADDR) ? s_accel_dev : s_gyro_dev;
    uint8_t tx[2] = { reg, val };
    return i2c_master_transmit(dev, tx, sizeof(tx), IMU_I2C_TIMEOUT_MS);
}

static esp_err_t i2c_read_regs(uint8_t dev_addr, uint8_t reg, uint8_t *buf, size_t len) {
    i2c_master_dev_handle_t dev = (dev_addr == FXOS8700_I2C_ADDR) ? s_accel_dev : s_gyro_dev;
    return i2c_master_transmit_receive(dev, &reg, 1, buf, len, IMU_I2C_TIMEOUT_MS);
}

#else /* Legacy driver/i2c.h (ESP-IDF 4.4 / 5.0 / 5.1) */

static esp_err_t i2c_bus_setup(void) {
    if (s_bus_initialized) {
        return ESP_OK;
    }

    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = IMU_I2C_SDA_GPIO,
        .scl_io_num = IMU_I2C_SCL_GPIO,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = IMU_I2C_FREQ_HZ,
    };

    esp_err_t err = i2c_param_config(IMU_I2C_PORT, &conf);
    if (err != ESP_OK) {
        ESP_LOGE(IMU_TAG, "Echec configuration I2C: %s", esp_err_to_name(err));
        return err;
    }

    err = i2c_driver_install(IMU_I2C_PORT, conf.mode, 0, 0, 0);
    if (err != ESP_OK) {
        ESP_LOGE(IMU_TAG, "Echec installation driver I2C: %s", esp_err_to_name(err));
        return err;
    }

    s_bus_initialized = true;
    return ESP_OK;
}

static esp_err_t i2c_write_reg(uint8_t dev_addr, uint8_t reg, uint8_t val) {
    uint8_t tx[2] = { reg, val };
    return i2c_master_write_to_device(
        IMU_I2C_PORT, dev_addr, tx, sizeof(tx), pdMS_TO_TICKS(IMU_I2C_TIMEOUT_MS)
    );
}

static esp_err_t i2c_read_regs(uint8_t dev_addr, uint8_t reg, uint8_t *buf, size_t len) {
    return i2c_master_write_read_device(
        IMU_I2C_PORT, dev_addr, &reg, 1, buf, len, pdMS_TO_TICKS(IMU_I2C_TIMEOUT_MS)
    );
}

#endif /* IMU_USE_NEW_I2C_DRIVER */

static esp_err_t fxos8700_init(void) {
    uint8_t who_am_i = 0;
    esp_err_t err = i2c_read_regs(FXOS8700_I2C_ADDR, FXOS8700_REG_WHO_AM_I, &who_am_i, 1);
    if (err != ESP_OK) {
        ESP_LOGE(IMU_TAG, "FXOS8700 inaccessible sur I2C (0x%02X): %s",
                 FXOS8700_I2C_ADDR, esp_err_to_name(err));
        return err;
    }
    if (who_am_i != FXOS8700_WHO_AM_I_VAL) {
        ESP_LOGE(IMU_TAG, "FXOS8700 WHO_AM_I inattendu: 0x%02X (attendu 0x%02X)",
                 who_am_i, FXOS8700_WHO_AM_I_VAL);
        return ESP_ERR_NOT_FOUND;
    }

    /* Mode veille obligatoire avant modification des registres */
    err = i2c_write_reg(FXOS8700_I2C_ADDR, FXOS8700_REG_CTRL_REG1, 0x00);
    if (err != ESP_OK) return err;

    /* Plage +/-8G (identique a accelerometre.setAccelRange(ACCEL_RANGE_8G)) */
    err = i2c_write_reg(FXOS8700_I2C_ADDR, FXOS8700_REG_XYZ_DATA_CFG, FXOS8700_ACCEL_RANGE_8G);
    if (err != ESP_OK) return err;

    /* Mode haute resolution */
    err = i2c_write_reg(FXOS8700_I2C_ADDR, FXOS8700_REG_CTRL_REG2, 0x02);
    if (err != ESP_OK) return err;

    /* Actif, mode normal, faible bruit, 100 Hz en mode hybride */
    err = i2c_write_reg(FXOS8700_I2C_ADDR, FXOS8700_REG_CTRL_REG1, 0x15);
    if (err != ESP_OK) return err;

    /* Configuration magnetometre : mode hybride, OSR = 16 */
    err = i2c_write_reg(FXOS8700_I2C_ADDR, FXOS8700_REG_MCTRL_REG1, 0x1F);
    if (err != ESP_OK) return err;

    /* Auto-incrementation vers 0x33 apres lecture de 0x06 */
    err = i2c_write_reg(FXOS8700_I2C_ADDR, FXOS8700_REG_MCTRL_REG2, 0x20);
    if (err != ESP_OK) return err;

    ESP_LOGI(IMU_TAG, "FXOS8700 initialise (+/-8G, 100 Hz).");
    return ESP_OK;
}

static esp_err_t fxas21002c_init(void) {
    uint8_t who_am_i = 0;
    esp_err_t err = i2c_read_regs(FXAS21002C_I2C_ADDR, FXAS21002C_REG_WHO_AM_I, &who_am_i, 1);
    if (err != ESP_OK) {
        ESP_LOGE(IMU_TAG, "FXAS21002C inaccessible sur I2C (0x%02X): %s",
                 FXAS21002C_I2C_ADDR, esp_err_to_name(err));
        return err;
    }
    if (who_am_i != FXAS21002C_WHO_AM_I_VAL) {
        ESP_LOGE(IMU_TAG, "FXAS21002C WHO_AM_I inattendu: 0x%02X (attendu 0x%02X)",
                 who_am_i, FXAS21002C_WHO_AM_I_VAL);
        return ESP_ERR_NOT_FOUND;
    }

    /* Mode veille avant de configurer CTRL_REG0 */
    err = i2c_write_reg(FXAS21002C_I2C_ADDR, FXAS21002C_REG_CTRL_REG1, 0x00);
    if (err != ESP_OK) return err;

    /* Plage +/-250 dps (valeur par defaut d'Adafruit_FXAS21002C::begin()) */
    err = i2c_write_reg(FXAS21002C_I2C_ADDR, FXAS21002C_REG_CTRL_REG0, FXAS21002C_RANGE_250DPS_CFG);
    if (err != ESP_OK) return err;

    /* Mode actif, ODR = 100 Hz (0x0E) */
    err = i2c_write_reg(FXAS21002C_I2C_ADDR, FXAS21002C_REG_CTRL_REG1, 0x0E);
    if (err != ESP_OK) return err;

    /* Stabilisation (60 ms + 1/ODR) */
    vTaskDelay(pdMS_TO_TICKS(100));

    ESP_LOGI(IMU_TAG, "FXAS21002C initialise (+/-250 dps, 100 Hz).");
    return ESP_OK;
}

esp_err_t imu_sensors_init(void) {
    esp_err_t err = i2c_bus_setup();
    if (err != ESP_OK) {
        return err;
    }

    err = fxos8700_init();
    if (err != ESP_OK) {
        return err;
    }

    err = fxas21002c_init();
    if (err != ESP_OK) {
        return err;
    }

    return ESP_OK;
}

void imu_fxos8700_decode_accel_8g(const uint8_t raw[6], imu_accel_t *accel) {
    /* Valeurs 14 bits signees alignees a gauche dans 16 bits (bits 1:0 = 0) */
    int16_t raw_x = (int16_t)((((uint16_t)raw[0] << 8) | raw[1]) & 0xFFFCU) / 4;
    int16_t raw_y = (int16_t)((((uint16_t)raw[2] << 8) | raw[3]) & 0xFFFCU) / 4;
    int16_t raw_z = (int16_t)((((uint16_t)raw[4] << 8) | raw[5]) & 0xFFFCU) / 4;

    const float scale = FXOS8700_ACCEL_MG_LSB_8G * SENSORS_GRAVITY_STANDARD;
    accel->x = (float)raw_x * scale;
    accel->y = (float)raw_y * scale;
    accel->z = (float)raw_z * scale;
}

void imu_fxas21002c_decode_gyro_250dps(const uint8_t raw[6], imu_gyro_t *gyro) {
    int16_t raw_x = (int16_t)(((uint16_t)raw[0] << 8) | raw[1]);
    int16_t raw_y = (int16_t)(((uint16_t)raw[2] << 8) | raw[3]);
    int16_t raw_z = (int16_t)(((uint16_t)raw[4] << 8) | raw[5]);

    const float scale = FXAS21002C_SENSITIVITY_250DPS * DEG_TO_RAD;
    gyro->x = (float)raw_x * scale;
    gyro->y = (float)raw_y * scale;
    gyro->z = (float)raw_z * scale;
}

esp_err_t imu_sensors_read(imu_accel_t *accel, imu_gyro_t *gyro) {
    if (accel == NULL || gyro == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t accel_raw[6] = {0};
    esp_err_t err = i2c_read_regs(FXOS8700_I2C_ADDR, FXOS8700_REG_OUT_X_MSB, accel_raw, sizeof(accel_raw));
    if (err != ESP_OK) {
        return err;
    }

    uint8_t gyro_raw[6] = {0};
    err = i2c_read_regs(FXAS21002C_I2C_ADDR, FXAS21002C_REG_OUT_X_MSB, gyro_raw, sizeof(gyro_raw));
    if (err != ESP_OK) {
        return err;
    }

    imu_fxos8700_decode_accel_8g(accel_raw, accel);
    imu_fxas21002c_decode_gyro_250dps(gyro_raw, gyro);
    return ESP_OK;
}
