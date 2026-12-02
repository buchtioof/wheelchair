#include "i2c_bus.h"
#include "fall_config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"

static const char *I2C_TAG = "I2C_BUS";

static bool s_bus_initialized = false;
static SemaphoreHandle_t s_i2c_mutex = NULL;

#if I2C_BUS_USE_NEW_DRIVER
static i2c_master_bus_handle_t s_bus_handle = NULL;
#endif

esp_err_t i2c_bus_init(void) {
    if (s_i2c_mutex == NULL) {
        s_i2c_mutex = xSemaphoreCreateMutex();
        if (s_i2c_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (s_bus_initialized) {
        return ESP_OK;
    }

#if I2C_BUS_USE_NEW_DRIVER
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
        ESP_LOGE(I2C_TAG, "Echec creation bus I2C: %s", esp_err_to_name(err));
        return err;
    }
#else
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
        ESP_LOGE(I2C_TAG, "Echec configuration I2C: %s", esp_err_to_name(err));
        return err;
    }

    err = i2c_driver_install(IMU_I2C_PORT, conf.mode, 0, 0, 0);
    if (err != ESP_OK) {
        ESP_LOGE(I2C_TAG, "Echec installation driver I2C: %s", esp_err_to_name(err));
        return err;
    }
#endif

    s_bus_initialized = true;
    ESP_LOGI(I2C_TAG, "Bus I2C%d initialise (SDA=%d, SCL=%d, %d Hz).",
             IMU_I2C_PORT, IMU_I2C_SDA_GPIO, IMU_I2C_SCL_GPIO, IMU_I2C_FREQ_HZ);
    return ESP_OK;
}

#if I2C_BUS_USE_NEW_DRIVER
esp_err_t i2c_bus_add_device(uint8_t addr, uint32_t scl_speed_hz, i2c_master_dev_handle_t *out_dev) {
    if (out_dev == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = i2c_bus_init();
    if (err != ESP_OK) {
        return err;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = scl_speed_hz,
    };

    if (s_i2c_mutex != NULL) {
        xSemaphoreTake(s_i2c_mutex, portMAX_DELAY);
    }
    err = i2c_master_bus_add_device(s_bus_handle, &dev_cfg, out_dev);
    if (s_i2c_mutex != NULL) {
        xSemaphoreGive(s_i2c_mutex);
    }

    if (err != ESP_OK) {
        ESP_LOGE(I2C_TAG, "Echec ajout peripherique I2C 0x%02X: %s", addr, esp_err_to_name(err));
    }
    return err;
}
#endif

esp_err_t i2c_bus_write(i2c_dev_ref_t dev, const uint8_t *tx, size_t tx_len, int timeout_ms) {
    if (!s_bus_initialized || tx == NULL || tx_len == 0) {
        return ESP_ERR_INVALID_STATE;
    }
#if I2C_BUS_USE_NEW_DRIVER
    if (dev == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
#endif

    if (s_i2c_mutex != NULL && xSemaphoreTake(s_i2c_mutex, pdMS_TO_TICKS(timeout_ms + 50)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

#if I2C_BUS_USE_NEW_DRIVER
    esp_err_t err = i2c_master_transmit(dev, tx, tx_len, timeout_ms);
#else
    esp_err_t err = i2c_master_write_to_device(
        IMU_I2C_PORT, dev, tx, tx_len, pdMS_TO_TICKS(timeout_ms)
    );
#endif

    if (s_i2c_mutex != NULL) {
        xSemaphoreGive(s_i2c_mutex);
    }
    return err;
}

esp_err_t i2c_bus_write_read(i2c_dev_ref_t dev,
                             const uint8_t *tx, size_t tx_len,
                             uint8_t *rx, size_t rx_len,
                             int timeout_ms) {
    if (!s_bus_initialized || tx == NULL || tx_len == 0 || rx == NULL || rx_len == 0) {
        return ESP_ERR_INVALID_STATE;
    }
#if I2C_BUS_USE_NEW_DRIVER
    if (dev == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
#endif

    if (s_i2c_mutex != NULL && xSemaphoreTake(s_i2c_mutex, pdMS_TO_TICKS(timeout_ms + 50)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

#if I2C_BUS_USE_NEW_DRIVER
    esp_err_t err = i2c_master_transmit_receive(dev, tx, tx_len, rx, rx_len, timeout_ms);
#else
    esp_err_t err = i2c_master_write_read_device(
        IMU_I2C_PORT, dev, tx, tx_len, rx, rx_len, pdMS_TO_TICKS(timeout_ms)
    );
#endif

    if (s_i2c_mutex != NULL) {
        xSemaphoreGive(s_i2c_mutex);
    }
    return err;
}
