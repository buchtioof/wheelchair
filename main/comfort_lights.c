#include "comfort_lights.h"
#include "comfort_config.h"
#include "adc1_bus.h"
#include "i2c_bus.h"

#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *COMFORT_TAG = "CONFORT";

/* ============================================================================
 * 1. Driver natif Sensirion SCD30 (I2C 0x61, 50 kHz, CRC-8 poly 0x31)
 * ============================================================================ */

#define SCD30_CMD_CONTINUOUS_MEAS   0x0010U
#define SCD30_CMD_DATA_READY        0x0202U
#define SCD30_CMD_READ_MEASUREMENT  0x0300U
#define SCD30_CMD_MEAS_INTERVAL     0x4600U
#define SCD30_CMD_GET_FW_VERSION    0xD100U

#if I2C_BUS_USE_NEW_DRIVER
static i2c_master_dev_handle_t s_scd30_dev = NULL;
#endif

static i2c_dev_ref_t scd30_dev_ref(void) {
#if I2C_BUS_USE_NEW_DRIVER
    return s_scd30_dev;
#else
    return SCD30_I2C_ADDR;
#endif
}

static uint8_t scd30_crc8(const uint8_t *data, size_t len) {
    uint8_t crc = 0xFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80U) ? (uint8_t)((crc << 1) ^ 0x31U) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static esp_err_t scd30_send_cmd_arg(uint16_t cmd, uint16_t arg) {
    uint8_t args[2] = { (uint8_t)(arg >> 8), (uint8_t)(arg & 0xFFU) };
    uint8_t tx[5] = {
        (uint8_t)(cmd >> 8),
        (uint8_t)(cmd & 0xFFU),
        args[0],
        args[1],
        scd30_crc8(args, 2),
    };
    return i2c_bus_write(scd30_dev_ref(), tx, sizeof(tx), SCD30_I2C_TIMEOUT_MS);
}

static bool scd30_read_words_ex(uint16_t cmd, uint16_t *words, size_t word_count, esp_err_t *out_err) {
    uint8_t tx[2] = { (uint8_t)(cmd >> 8), (uint8_t)(cmd & 0xFFU) };
    uint8_t rx[18]; /* max 6 mots = 18 octets */
    if (word_count * 3 > sizeof(rx)) {
        if (out_err) *out_err = ESP_ERR_INVALID_ARG;
        return false;
    }

    /* Ecriture + pause atomique de 4 ms (sans pdMS_TO_TICKS(4) qui vaut 0 a 100 Hz) + lecture */
    esp_err_t err = i2c_bus_write_delay_read(
        scd30_dev_ref(), tx, sizeof(tx), rx, word_count * 3, 4000, SCD30_I2C_TIMEOUT_MS
    );
    if (out_err) *out_err = err;
    if (err != ESP_OK) {
        return false;
    }

    for (size_t i = 0; i < word_count; i++) {
        const uint8_t *p = &rx[i * 3];
        if (scd30_crc8(p, 2) != p[2]) {
            if (out_err) *out_err = ESP_ERR_INVALID_CRC;
            return false;
        }
        words[i] = ((uint16_t)p[0] << 8) | p[1];
    }
    return true;
}

static bool scd30_read_words(uint16_t cmd, uint16_t *words, size_t word_count) {
    return scd30_read_words_ex(cmd, words, word_count, NULL);
}

static float words_to_float(uint16_t msw, uint16_t lsw) {
    uint32_t raw = ((uint32_t)msw << 16) | (uint32_t)lsw;
    float val = 0.0f;
    memcpy(&val, &raw, sizeof(val));
    return val;
}

static bool scd30_probe_and_start(void) {
#if I2C_BUS_USE_NEW_DRIVER
    if (s_scd30_dev == NULL) {
        if (i2c_bus_add_device_ex(SCD30_I2C_ADDR, SCD30_I2C_FREQ_HZ, SCD30_I2C_SCL_WAIT_US, &s_scd30_dev) != ESP_OK) {
            return false;
        }
    }
#endif

    uint16_t fw = 0;
    esp_err_t err = ESP_OK;
    if (!scd30_read_words_ex(SCD30_CMD_GET_FW_VERSION, &fw, 1, &err)) {
        ESP_LOGW(COMFORT_TAG, "SCD30 introuvable sur le bus I2C (0x%02X): %s.",
                 SCD30_I2C_ADDR, esp_err_to_name(err));
        return false;
    }

    /* Intervalle de mesure 2 s et demarrage mesure continue (pression ambiante 0 = desactivee) */
    scd30_send_cmd_arg(SCD30_CMD_MEAS_INTERVAL, 2);
    vTaskDelay(pdMS_TO_TICKS(20));
    if (scd30_send_cmd_arg(SCD30_CMD_CONTINUOUS_MEAS, 0) != ESP_OK) {
        ESP_LOGW(COMFORT_TAG, "SCD30 detecte (FW %u.%u) mais echec demarrage mesure.",
                 (unsigned)(fw >> 8), (unsigned)(fw & 0xFFU));
        return false;
    }

    ESP_LOGI(COMFORT_TAG, "Capteur SCD30 detecte sur I2C (0x%02X, FW %u.%u).",
             SCD30_I2C_ADDR, (unsigned)(fw >> 8), (unsigned)(fw & 0xFFU));
    return true;
}

static bool scd30_data_ready(void) {
    uint16_t ready = 0;
    if (!scd30_read_words(SCD30_CMD_DATA_READY, &ready, 1)) {
        return false;
    }
    return (ready == 1);
}

static bool scd30_read_measurement(float *co2, float *temp, float *hum) {
    uint16_t words[6] = {0};
    if (!scd30_read_words(SCD30_CMD_READ_MEASUREMENT, words, 6)) {
        return false;
    }

    float c = words_to_float(words[0], words[1]);
    float t = words_to_float(words[2], words[3]);
    float h = words_to_float(words[4], words[5]);

    if (!isfinite(c) || !isfinite(t) || !isfinite(h)) {
        return false;
    }

    *co2 = c;
    *temp = t;
    *hum = h;
    return true;
}

/* ============================================================================
 * 2. Etat partage (protege par mutex) et logique Confort & Eclairage
 * ============================================================================ */

static SemaphoreHandle_t s_comfort_mutex = NULL;

static bool s_scd30_detecte = false;
static bool s_premiere_mesure_ok = false;
static float s_derniere_temp = 0.0f;
static float s_derniere_humidite = 0.0f;
static float s_dernier_co2 = 0.0f;

static int s_luminosite = 0;
static bool s_il_fait_sombre = false;
static bool s_obscurite_confirmee = false;
static uint32_t s_debut_detection_sombre = 0;
static uint32_t s_tempo_ms = 0;
static bool s_forcer_phares = false;
static bool s_eclairage_actif = false;
static bool s_etat_led_arriere = false;

static bool s_log_climat_immediat = false;

static uint32_t uptime_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static const char *calculer_alerte_thermique_locked(void) {
    if (!s_scd30_detecte || !s_premiere_mesure_ok) {
        return "normal";
    }
    if (s_derniere_temp > COMFORT_SEUIL_CHALEUR_C) {
        return "chaleur";
    }
    if (s_derniere_temp < COMFORT_SEUIL_FROID_C) {
        return "froid";
    }
    return "normal";
}

static void log_climat_snapshot(bool scd_ok, bool mes_ok, float temp, float hum, float co2) {
    if (!scd_ok || !mes_ok) {
        ESP_LOGI(COMFORT_TAG, "[ATTENTE] SCD30 non detecte ou premiere mesure en cours (SDA=21, SCL=22).");
        return;
    }

    ESP_LOGI(COMFORT_TAG, "[MESURE SCD30] Temperature : %.1f C | Humidite : %.1f %% | CO2 : %.0f ppm",
             temp, hum, co2);
    if (temp > COMFORT_SEUIL_CHALEUR_C) {
        ESP_LOGW(COMFORT_TAG, "[ALERTE] Avertissement CHALEUR (> %.0f C) !", COMFORT_SEUIL_CHALEUR_C);
    } else if (temp < COMFORT_SEUIL_FROID_C) {
        ESP_LOGW(COMFORT_TAG, "[ALERTE] Avertissement FROID (< %.0f C) !", COMFORT_SEUIL_FROID_C);
    } else {
        ESP_LOGI(COMFORT_TAG, "[INFO] Confort thermique normal (%.0f - %.0f C).",
                 COMFORT_SEUIL_FROID_C, COMFORT_SEUIL_CHALEUR_C);
    }
}

esp_err_t comfort_lights_init(void) {
    if (s_comfort_mutex == NULL) {
        s_comfort_mutex = xSemaphoreCreateMutex();
        if (s_comfort_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    gpio_reset_pin(COMFORT_LED_PHARES_GPIO);
    gpio_set_direction(COMFORT_LED_PHARES_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(COMFORT_LED_PHARES_GPIO, 0);

    gpio_reset_pin(COMFORT_LED_ARRIERE_GPIO);
    gpio_set_direction(COMFORT_LED_ARRIERE_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(COMFORT_LED_ARRIERE_GPIO, 0);

    esp_err_t err = adc1_bus_init();
    if (err != ESP_OK) {
        return err;
    }
    err = adc1_bus_config_channel(COMFORT_LDR_ADC_CHANNEL);
    if (err != ESP_OK) {
        return err;
    }

    err = i2c_bus_init();
    if (err != ESP_OK) {
        return err;
    }

    s_scd30_detecte = scd30_probe_and_start();

    ESP_LOGI(COMFORT_TAG,
             "Module Confort & Eclairage pret (Phares=GPIO%d, Feu arr.=GPIO%d, LDR=ADC1_CH%d/GPIO39).",
             (int)COMFORT_LED_PHARES_GPIO, (int)COMFORT_LED_ARRIERE_GPIO, (int)COMFORT_LDR_ADC_CHANNEL);
    return ESP_OK;
}

void comfort_lights_get_snapshot(comfort_snapshot_t *out) {
    if (out == NULL) {
        return;
    }

    if (s_comfort_mutex != NULL) {
        xSemaphoreTake(s_comfort_mutex, portMAX_DELAY);
    }

    out->scd30_ok = s_scd30_detecte;
    out->mesure_ok = s_premiere_mesure_ok;
    out->temperature = s_derniere_temp;
    out->humidite = s_derniere_humidite;
    out->co2 = s_dernier_co2;
    out->alerte_thermique = calculer_alerte_thermique_locked();
    out->luminosite = s_luminosite;
    out->seuil_sombre = COMFORT_SEUIL_ALLUMAGE_SOMBRE;
    out->seuil_clair = COMFORT_SEUIL_EXTINCTION_CLAIR;
    out->il_fait_sombre = s_il_fait_sombre;
    out->obscurite_confirmee = s_obscurite_confirmee;
    out->tempo_ms = s_tempo_ms;
    out->forcer_phares = s_forcer_phares;
    out->eclairage_actif = s_eclairage_actif;
    out->feu_arriere_on = s_etat_led_arriere;

    if (s_comfort_mutex != NULL) {
        xSemaphoreGive(s_comfort_mutex);
    }
}

bool comfort_lights_toggle_override(void) {
    if (s_comfort_mutex != NULL) {
        xSemaphoreTake(s_comfort_mutex, portMAX_DELAY);
    }

    s_forcer_phares = !s_forcer_phares;
    bool nouvel_etat = s_forcer_phares;

    if (s_comfort_mutex != NULL) {
        xSemaphoreGive(s_comfort_mutex);
    }

    ESP_LOGI(COMFORT_TAG, "[CMD] Allumage force (interface) : %s", nouvel_etat ? "ACTIVE" : "DESACTIVE");
    return nouvel_etat;
}

void comfort_lights_log_now(void) {
    if (s_comfort_mutex != NULL) {
        xSemaphoreTake(s_comfort_mutex, portMAX_DELAY);
    }
    s_log_climat_immediat = true;
    if (s_comfort_mutex != NULL) {
        xSemaphoreGive(s_comfort_mutex);
    }
}

void comfort_lights_task(void *pvParameters) {
    (void)pvParameters;

    uint32_t start_ms = uptime_ms();
    bool bus_scanned = false;
    uint32_t dernier_poll_scd30 = 0;
    uint32_t prochain_probe_scd30 = start_ms + 1500U;
    uint32_t dernier_clignotement = 0;
    uint32_t dernier_log_ldr = 0;
    uint32_t prochain_diag_ms = start_ms + 3000U;

    while (1) {
        uint32_t maintenant = uptime_ms();

        /* Scan I2C unique 1 s apres le demarrage (diagnostic cablage capteurs) */
        if (!bus_scanned && (maintenant - start_ms >= 1000U)) {
            bus_scanned = true;
            i2c_bus_scan();
        }

        /* 1. Detection differee ou lecture SCD30 hors mutex */
        if (!s_scd30_detecte) {
            if ((int32_t)(maintenant - prochain_probe_scd30) >= 0) {
                prochain_probe_scd30 = maintenant + 5000U;
                if (scd30_probe_and_start()) {
                    if (s_comfort_mutex != NULL) {
                        xSemaphoreTake(s_comfort_mutex, portMAX_DELAY);
                    }
                    s_scd30_detecte = true;
                    if (s_comfort_mutex != NULL) {
                        xSemaphoreGive(s_comfort_mutex);
                    }
                }
            }
        } else if (maintenant - dernier_poll_scd30 >= 500U) {
            dernier_poll_scd30 = maintenant;
            if (scd30_data_ready()) {
                float c = 0.0f, t = 0.0f, h = 0.0f;
                if (scd30_read_measurement(&c, &t, &h)) {
                    if (s_comfort_mutex != NULL) {
                        xSemaphoreTake(s_comfort_mutex, portMAX_DELAY);
                    }
                    s_derniere_temp = t;
                    s_derniere_humidite = h;
                    s_dernier_co2 = c;
                    s_premiere_mesure_ok = true;
                    if (s_comfort_mutex != NULL) {
                        xSemaphoreGive(s_comfort_mutex);
                    }
                } else {
                    ESP_LOGW(COMFORT_TAG, "[ERREUR] Echec de lecture des donnees du SCD30.");
                }
            }
        }

        /* 2. Lecture luminosite Grove (GPIO 39 / ADC1_CH3) */
        int valeur_ldr = 0;
        bool ldr_ok = (adc1_bus_read(COMFORT_LDR_ADC_CHANNEL, &valeur_ldr) == ESP_OK);

        bool do_log_climat = false;
        bool snap_scd_ok = false, snap_mes_ok = false;
        float snap_t = 0.0f, snap_h = 0.0f, snap_c = 0.0f;

        if (s_comfort_mutex != NULL) {
            xSemaphoreTake(s_comfort_mutex, portMAX_DELAY);
        }

        if (ldr_ok) {
            s_luminosite = valeur_ldr;

            /* Detection brute avec hysteresis */
            if (valeur_ldr < COMFORT_SEUIL_ALLUMAGE_SOMBRE) {
                s_il_fait_sombre = true;
            } else if (valeur_ldr > COMFORT_SEUIL_EXTINCTION_CLAIR) {
                s_il_fait_sombre = false;
            }

            /* Temporisation de 2 secondes avant validation de l'obscurite */
            if (s_il_fait_sombre) {
                if (s_debut_detection_sombre == 0) {
                    s_debut_detection_sombre = (maintenant == 0) ? 1U : maintenant;
                    s_tempo_ms = 0;
                    if (!s_obscurite_confirmee && !s_forcer_phares) {
                        ESP_LOGI(COMFORT_TAG, "[TEMPO] Obscurite detectee -> allumage dans 2 secondes...");
                    }
                } else if (!s_obscurite_confirmee) {
                    uint32_t elapsed = maintenant - s_debut_detection_sombre;
                    if (elapsed >= COMFORT_DELAI_ALLUMAGE_MS) {
                        s_obscurite_confirmee = true;
                        s_tempo_ms = COMFORT_DELAI_ALLUMAGE_MS;
                    } else {
                        s_tempo_ms = elapsed;
                    }
                } else {
                    s_tempo_ms = COMFORT_DELAI_ALLUMAGE_MS;
                }
            } else {
                if (s_debut_detection_sombre != 0 && !s_obscurite_confirmee && !s_forcer_phares) {
                    ESP_LOGI(COMFORT_TAG, "[TEMPO] Lumiere revenue avant 2s -> allumage annule.");
                }
                s_debut_detection_sombre = 0;
                s_obscurite_confirmee = false;
                s_tempo_ms = 0;
            }
        }

        bool nouvel_etat = s_obscurite_confirmee || s_forcer_phares;
        if (nouvel_etat != s_eclairage_actif) {
            s_eclairage_actif = nouvel_etat;
            ESP_LOGI(COMFORT_TAG, "[ECLAIRAGE] Etat change -> %s",
                     s_eclairage_actif ? "ALLUME (phares + feu arriere)" : "ETEINT");

            if (!s_eclairage_actif) {
                gpio_set_level(COMFORT_LED_PHARES_GPIO, 0);
                gpio_set_level(COMFORT_LED_ARRIERE_GPIO, 0);
                s_etat_led_arriere = false;
            } else {
                gpio_set_level(COMFORT_LED_PHARES_GPIO, 1);
                s_etat_led_arriere = true;
                gpio_set_level(COMFORT_LED_ARRIERE_GPIO, 1);
                dernier_clignotement = maintenant;
            }
        }

        if (s_eclairage_actif && (maintenant - dernier_clignotement >= COMFORT_INTERVALLE_CLIGNOT_MS)) {
            dernier_clignotement = maintenant;
            s_etat_led_arriere = !s_etat_led_arriere;
            gpio_set_level(COMFORT_LED_ARRIERE_GPIO, s_etat_led_arriere ? 1 : 0);
        }

        if (s_log_climat_immediat || ((int32_t)(maintenant - prochain_diag_ms) >= 0)) {
            s_log_climat_immediat = false;
            prochain_diag_ms = maintenant + COMFORT_INTERVALLE_MESURE_MS;
            do_log_climat = true;
            snap_scd_ok = s_scd30_detecte;
            snap_mes_ok = s_premiere_mesure_ok;
            snap_t = s_derniere_temp;
            snap_h = s_derniere_humidite;
            snap_c = s_dernier_co2;
        }

        int diag_ldr = s_luminosite;

        if (s_comfort_mutex != NULL) {
            xSemaphoreGive(s_comfort_mutex);
        }

        if (maintenant - dernier_log_ldr >= COMFORT_INTERVALLE_LOG_LDR_MS) {
            dernier_log_ldr = maintenant;
            ESP_LOGI(COMFORT_TAG, "[LUMINOSITE] Valeur Grove = %d / 4095 (Allume < %d | Eteint > %d)",
                     diag_ldr, COMFORT_SEUIL_ALLUMAGE_SOMBRE, COMFORT_SEUIL_EXTINCTION_CLAIR);
        }

        if (do_log_climat) {
            log_climat_snapshot(snap_scd_ok, snap_mes_ok, snap_t, snap_h, snap_c);
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
