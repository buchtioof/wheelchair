#include "cardio_monitor.h"
#include "cardio_config.h"
#include "adc1_bus.h"
#include "i2c_bus.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

static const char *CARDIO_TAG = "CARDIO";

#define TAILLE_MOY_BPM      4
#define TAILLE_MOY_TEMP     4
#define PULSE_BIN_SAMPLES   20
#define PULSE_SAMPLE_US     500

/* ============================================================================
 * Utilitaires mathematiques et temps
 * ============================================================================ */

static uint32_t uptime_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static float clampf(float val, float min_v, float max_v) {
    if (val < min_v) return min_v;
    if (val > max_v) return max_v;
    return val;
}

/* Verifie que le rythme cardiaque est regulier (rejette le bruit aleatoire) */
static bool calculer_bpm_fiable(const int *tab, int n, int *bpm_out, int *ecart_out) {
    if (n < 3) {
        return false;
    }

    int tmp[TAILLE_MOY_BPM];
    for (int i = 0; i < n; i++) {
        tmp[i] = tab[i];
    }
    for (int i = 0; i < n - 1; i++) {
        for (int j = i + 1; j < n; j++) {
            if (tmp[j] < tmp[i]) {
                int x = tmp[i];
                tmp[i] = tmp[j];
                tmp[j] = x;
            }
        }
    }

    if (n == 3) {
        *ecart_out = tmp[2] - tmp[0];
        *bpm_out = tmp[1];
        return (*ecart_out <= 18); /* 3 battements coherents */
    }

    /* n == 4 : au moins 3 des 4 battements doivent etre coherents */
    *ecart_out = tmp[2] - tmp[1];
    *bpm_out = (tmp[1] + tmp[2]) / 2;
    bool trois_coherents = ((tmp[2] - tmp[0]) <= 20) || ((tmp[3] - tmp[1]) <= 20);
    return (*ecart_out <= 14) && trois_coherents;
}

static float moyenne_sans_extremes_float(const float *tab, int n) {
    float tmp[TAILLE_MOY_TEMP];
    for (int i = 0; i < n; i++) {
        tmp[i] = tab[i];
    }
    for (int i = 0; i < n - 1; i++) {
        for (int j = i + 1; j < n; j++) {
            if (tmp[j] < tmp[i]) {
                float x = tmp[i];
                tmp[i] = tmp[j];
                tmp[j] = x;
            }
        }
    }

    if (n == 1) return tmp[0];
    if (n == 2) return (tmp[0] + tmp[1]) / 2.0f;
    if (n == 3) return tmp[1];
    return (tmp[1] + tmp[2]) / 2.0f;
}

/* ============================================================================
 * 1. Echantillonnage KY-039 (ADC1 GPIO 34, tranches de 10 ms = 20 x 500 us)
 * ============================================================================ */

static esp_timer_handle_t s_pulse_timer = NULL;
static QueueHandle_t s_bin_queue = NULL;

static int32_t s_pulse_sum = 0;
static int s_pulse_sample_idx = 0;

static void pulse_timer_cb(void *arg) {
    (void)arg;

    int raw = 0;
    if (adc1_bus_read(CARDIO_PULSE_ADC_CHANNEL, &raw) == ESP_OK) {
        s_pulse_sum += raw;
    } else {
        s_pulse_sum += 2048;
    }
    s_pulse_sample_idx++;

    if (s_pulse_sample_idx >= PULSE_BIN_SAMPLES) {
        float bin = (float)s_pulse_sum / (float)PULSE_BIN_SAMPLES;
        s_pulse_sum = 0;
        s_pulse_sample_idx = 0;

        if (s_bin_queue != NULL && xQueueSend(s_bin_queue, &bin, 0) != pdTRUE) {
            float dropped = 0.0f;
            xQueueReceive(s_bin_queue, &dropped, 0);
            xQueueSend(s_bin_queue, &bin, 0);
        }
    }
}

static float lire_tranche_10ms_sync(void) {
    int32_t somme = 0;
    for (int i = 0; i < PULSE_BIN_SAMPLES; i++) {
        int raw = 2048;
        if (adc1_bus_read(CARDIO_PULSE_ADC_CHANNEL, &raw) == ESP_OK) {
            somme += raw;
        } else {
            somme += 2048;
        }
        esp_rom_delay_us(PULSE_SAMPLE_US);
    }
    return (float)somme / (float)PULSE_BIN_SAMPLES;
}

static esp_err_t pulse_adc_init(void) {
    esp_err_t err = adc1_bus_init();
    if (err != ESP_OK) {
        return err;
    }

    err = adc1_bus_config_channel(CARDIO_PULSE_ADC_CHANNEL);
    if (err != ESP_OK) {
        ESP_LOGE(CARDIO_TAG, "Echec config canal ADC pouls: %s", esp_err_to_name(err));
        return err;
    }

    s_bin_queue = xQueueCreate(4, sizeof(float));
    if (s_bin_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

/* ============================================================================
 * 2. Capteur IR MLX90614 (SMBus sur I2C0, adresse 0x5A)
 * ============================================================================ */

#define MLX90614_REG_TA     0x06
#define MLX90614_REG_TOBJ1  0x07

static bool s_mlx_present = false;
#if I2C_BUS_USE_NEW_DRIVER
static i2c_master_dev_handle_t s_mlx_dev = NULL;
#endif

static i2c_dev_ref_t mlx_dev_ref(void) {
#if I2C_BUS_USE_NEW_DRIVER
    return s_mlx_dev;
#else
    return MLX90614_I2C_ADDR;
#endif
}

static bool mlx90614_read_temp_reg(uint8_t reg, float *out_c) {
    uint8_t rx[3] = {0};
    esp_err_t err = i2c_bus_write_read(mlx_dev_ref(), &reg, 1, rx, sizeof(rx), CARDIO_I2C_TIMEOUT_MS);
    if (err != ESP_OK) {
        return false;
    }
    /* Bit 15 = drapeau d'erreur sur MLX90614 */
    if (rx[1] & 0x80U) {
        return false;
    }
    uint16_t raw = (uint16_t)rx[0] | ((uint16_t)rx[1] << 8);
    *out_c = ((float)raw * 0.02f) - 273.15f;
    return isfinite(*out_c);
}

static void mlx90614_probe_init(float *temp_ambiante, float *seuil_dynamique) {
#if I2C_BUS_USE_NEW_DRIVER
    if (s_mlx_dev == NULL) {
        if (i2c_bus_add_device(MLX90614_I2C_ADDR, CARDIO_I2C_FREQ_HZ, &s_mlx_dev) != ESP_OK) {
            s_mlx_present = false;
            return;
        }
    }
#endif

    float amb = 0.0f;
    if (mlx90614_read_temp_reg(MLX90614_REG_TA, &amb)) {
        s_mlx_present = true;
        ESP_LOGI(CARDIO_TAG, "MLX90614 detecte (0x%02X, Ta=%.1f C).", MLX90614_I2C_ADDR, amb);
        if (amb > 10.0f && amb < 30.0f) {
            *temp_ambiante = amb;
            *seuil_dynamique = clampf(amb + 3.0f, 24.5f, 27.0f);
        }
    } else {
        s_mlx_present = false;
        ESP_LOGW(CARDIO_TAG, "MLX90614 absent sur I2C (0x%02X) : bascule sur DS18B20 si present.", MLX90614_I2C_ADDR);
    }
}

/* ============================================================================
 * 3. Capteur DS18B20 (1-Wire sur GPIO 32, secours)
 * ============================================================================ */

static portMUX_TYPE s_ow_spinlock = portMUX_INITIALIZER_UNLOCKED;
static bool s_ds18b20_present = false;

static bool ow_reset(void) {
    gpio_set_level(CARDIO_ONEWIRE_GPIO, 0);
    esp_rom_delay_us(480);

    portENTER_CRITICAL(&s_ow_spinlock);
    gpio_set_level(CARDIO_ONEWIRE_GPIO, 1);
    esp_rom_delay_us(70);
    int presence = gpio_get_level(CARDIO_ONEWIRE_GPIO);
    portEXIT_CRITICAL(&s_ow_spinlock);

    esp_rom_delay_us(410);
    return (presence == 0);
}

static void ow_write_bit(int bit) {
    portENTER_CRITICAL(&s_ow_spinlock);
    gpio_set_level(CARDIO_ONEWIRE_GPIO, 0);
    if (bit) {
        esp_rom_delay_us(6);
        gpio_set_level(CARDIO_ONEWIRE_GPIO, 1);
        esp_rom_delay_us(64);
    } else {
        esp_rom_delay_us(60);
        gpio_set_level(CARDIO_ONEWIRE_GPIO, 1);
        esp_rom_delay_us(10);
    }
    portEXIT_CRITICAL(&s_ow_spinlock);
}

static int ow_read_bit(void) {
    portENTER_CRITICAL(&s_ow_spinlock);
    gpio_set_level(CARDIO_ONEWIRE_GPIO, 0);
    esp_rom_delay_us(6);
    gpio_set_level(CARDIO_ONEWIRE_GPIO, 1);
    esp_rom_delay_us(9);
    int bit = gpio_get_level(CARDIO_ONEWIRE_GPIO);
    portEXIT_CRITICAL(&s_ow_spinlock);

    esp_rom_delay_us(55);
    return bit;
}

static void ow_write_byte(uint8_t byte) {
    for (int i = 0; i < 8; i++) {
        ow_write_bit(byte & 0x01U);
        byte >>= 1;
    }
}

static uint8_t ow_read_byte(void) {
    uint8_t byte = 0;
    for (int i = 0; i < 8; i++) {
        byte >>= 1;
        if (ow_read_bit()) {
            byte |= 0x80U;
        }
    }
    return byte;
}

static uint8_t ow_crc8(const uint8_t *data, size_t len) {
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        uint8_t inbyte = data[i];
        for (int j = 0; j < 8; j++) {
            uint8_t mix = (crc ^ inbyte) & 0x01U;
            crc >>= 1;
            if (mix) {
                crc ^= 0x8CU;
            }
            inbyte >>= 1;
        }
    }
    return crc;
}

static void ds18b20_request_conversion(void) {
    if (!ow_reset()) {
        return;
    }
    ow_write_byte(0xCC); /* Skip ROM */
    ow_write_byte(0x44); /* Convert T */
}

static void ds18b20_init(void) {
    gpio_reset_pin(CARDIO_ONEWIRE_GPIO);
    gpio_set_direction(CARDIO_ONEWIRE_GPIO, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_pull_mode(CARDIO_ONEWIRE_GPIO, GPIO_PULLUP_ONLY);
    gpio_set_level(CARDIO_ONEWIRE_GPIO, 1);

    if (!ow_reset()) {
        s_ds18b20_present = false;
        ESP_LOGW(CARDIO_TAG, "DS18B20 non detecte sur GPIO %d.", (int)CARDIO_ONEWIRE_GPIO);
        return;
    }

    s_ds18b20_present = true;
    /* Resolution 9 bits (identique a setResolution(9) dans le .ino) */
    ow_write_byte(0xCC);
    ow_write_byte(0x4E); /* Write Scratchpad */
    ow_write_byte(0x00);
    ow_write_byte(0x00);
    ow_write_byte(0x1F); /* 9 bits */

    ds18b20_request_conversion();
    ESP_LOGI(CARDIO_TAG, "DS18B20 initialise sur GPIO %d (9 bits).", (int)CARDIO_ONEWIRE_GPIO);
}

static float ds18b20_read_and_trigger(void) {
    if (!ow_reset()) {
        return -127.0f;
    }
    ow_write_byte(0xCC); /* Skip ROM */
    ow_write_byte(0xBE); /* Read Scratchpad */

    uint8_t sp[9] = {0};
    for (int i = 0; i < 9; i++) {
        sp[i] = ow_read_byte();
    }

    if (ow_crc8(sp, 8) != sp[8]) {
        ds18b20_request_conversion();
        return -127.0f;
    }

    int16_t raw = (int16_t)(((uint16_t)sp[1] << 8) | sp[0]);
    float temp_c = (float)raw / 16.0f;

    ds18b20_request_conversion();
    return temp_c;
}

/* ============================================================================
 * 4. Etat partage (protege par mutex) et logique de surveillance
 * ============================================================================ */

static SemaphoreHandle_t s_cardio_mutex = NULL;

/* Variables pouls */
static float s_bin_precedent = 2048.0f;
static float s_dc = 2048.0f;
static float s_ac_lisse = 0.0f;
static float s_enveloppe = 8.0f;
static bool s_pic_en_cours = false;
static uint32_t s_dernier_battement = 0;

static int s_historique_bpm[TAILLE_MOY_BPM] = {0};
static int s_index_bpm = 0;
static int s_nb_mesures_bpm = 0;
static int s_bpm_stable = 0;
static int s_ecart_bpm = 0;
static bool s_doigt_pouls = false;
static bool s_pouls_fiable = false;

/* Variables temperature */
static float s_historique_temp[TAILLE_MOY_TEMP] = {0};
static int s_index_temp = 0;
static int s_nb_mesures_temp = 0;
static int s_echantillons_chauffe = 0;
static float s_temp_brute = 0.0f;
static float s_temp_ambiante = 21.0f;
static float s_temp_stable = 0.0f;
static bool s_doigt_temp = false;
static float s_seuil_temp_dynamique = CARDIO_SEUIL_PRESENCE_TEMP;

/* Seuils medicaux en RAM et confirmation 5 s */
static int s_seuil_pouls_min = CARDIO_DEFAULT_POULS_MIN;
static int s_seuil_pouls_max = CARDIO_DEFAULT_POULS_MAX;
static float s_seuil_temp_min = CARDIO_DEFAULT_TEMP_MIN;
static float s_seuil_temp_max = CARDIO_DEFAULT_TEMP_MAX;

static uint32_t s_debut_alerte = 0;
static bool s_alerte_instantanee = false;
static bool s_alerte_confirmee = false;

static uint32_t s_dernier_scan_temp = 0;
static uint32_t s_dernier_affichage = 0;

esp_err_t cardio_monitor_init(void) {
    if (s_cardio_mutex == NULL) {
        s_cardio_mutex = xSemaphoreCreateMutex();
        if (s_cardio_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    esp_err_t err = i2c_bus_init();
    if (err != ESP_OK) {
        return err;
    }

    err = pulse_adc_init();
    if (err != ESP_OK) {
        return err;
    }

    /* Initialise la baseline du capteur de pouls pour eviter tout faux pic au demarrage */
    s_bin_precedent = lire_tranche_10ms_sync();
    s_dc = s_bin_precedent;

    mlx90614_probe_init(&s_temp_ambiante, &s_seuil_temp_dynamique);
    ds18b20_init();

    const esp_timer_create_args_t timer_args = {
        .callback = pulse_timer_cb,
        .name = "pulse_adc_500us",
    };
    err = esp_timer_create(&timer_args, &s_pulse_timer);
    if (err != ESP_OK) {
        ESP_LOGE(CARDIO_TAG, "Echec creation timer ADC pouls: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_timer_start_periodic(s_pulse_timer, PULSE_SAMPLE_US);
    if (err != ESP_OK) {
        ESP_LOGE(CARDIO_TAG, "Echec demarrage timer ADC pouls: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(CARDIO_TAG, "Module cardio/temperature initialise (KY-039 ADC1_CH6, 1-Wire GPIO%d).",
             (int)CARDIO_ONEWIRE_GPIO);
    return ESP_OK;
}

void cardio_monitor_get_snapshot(cardio_snapshot_t *out) {
    if (out == NULL) {
        return;
    }

    if (s_cardio_mutex != NULL) {
        xSemaphoreTake(s_cardio_mutex, portMAX_DELAY);
    }

    bool pouls_pret = (s_doigt_pouls && s_pouls_fiable);
    bool temp_prete = (s_doigt_temp && s_nb_mesures_temp >= 3);

    out->bpm = pouls_pret ? s_bpm_stable : 0;
    out->doigt = (pouls_pret || temp_prete);
    out->pouls_pret = pouls_pret;
    out->temp_prete = temp_prete;
    out->doigt_pouls = s_doigt_pouls;
    out->doigt_temp = s_doigt_temp;
    out->temp = temp_prete ? s_temp_stable : 0.0f;
    out->pmin = s_seuil_pouls_min;
    out->pmax = s_seuil_pouls_max;
    out->tmin = s_seuil_temp_min;
    out->tmax = s_seuil_temp_max;
    out->alerte_confirmee = s_alerte_confirmee;
    out->verif_alerte = (s_alerte_instantanee && !s_alerte_confirmee);

    if (s_cardio_mutex != NULL) {
        xSemaphoreGive(s_cardio_mutex);
    }
}

void cardio_monitor_set_thresholds(bool has_pmin, int pmin,
                                   bool has_pmax, int pmax,
                                   bool has_tmin, float tmin,
                                   bool has_tmax, float tmax) {
    if (s_cardio_mutex != NULL) {
        xSemaphoreTake(s_cardio_mutex, portMAX_DELAY);
    }

    if (has_pmin) s_seuil_pouls_min = pmin;
    if (has_pmax) s_seuil_pouls_max = pmax;
    if (has_tmin) s_seuil_temp_min = tmin;
    if (has_tmax) s_seuil_temp_max = tmax;

    ESP_LOGI(CARDIO_TAG, "Seuils mis a jour : Pouls [%d..%d] BPM | Temp [%.1f..%.1f] C",
             s_seuil_pouls_min, s_seuil_pouls_max, s_seuil_temp_min, s_seuil_temp_max);

    if (s_cardio_mutex != NULL) {
        xSemaphoreGive(s_cardio_mutex);
    }
}

void cardio_monitor_task(void *pvParameters) {
    (void)pvParameters;

    float bin_actuel = 2048.0f;
    uint32_t prochain_probe_mlx = uptime_ms() + 1500U;

    while (1) {
        bool has_bin = (s_bin_queue != NULL &&
                        xQueueReceive(s_bin_queue, &bin_actuel, pdMS_TO_TICKS(50)) == pdTRUE);
        uint32_t maintenant = uptime_ms();

        /* Nouvelle tentative de detection MLX90614 si absent au demarrage rapide */
        if (!s_mlx_present && ((int32_t)(maintenant - prochain_probe_mlx) >= 0)) {
            prochain_probe_mlx = maintenant + 5000U;
            float amb_init = s_temp_ambiante;
            float seuil_init = s_seuil_temp_dynamique;
            mlx90614_probe_init(&amb_init, &seuil_init);
            if (s_mlx_present) {
                if (s_cardio_mutex != NULL) {
                    xSemaphoreTake(s_cardio_mutex, portMAX_DELAY);
                }
                s_temp_ambiante = amb_init;
                s_seuil_temp_dynamique = seuil_init;
                if (s_cardio_mutex != NULL) {
                    xSemaphoreGive(s_cardio_mutex);
                }
            }
        }

        /* Lecture capteur temperature hors mutex pour ne pas bloquer l'API HTTP */
        bool need_temp_scan = false;
        if (s_cardio_mutex != NULL) {
            xSemaphoreTake(s_cardio_mutex, portMAX_DELAY);
        }
        if (maintenant - s_dernier_scan_temp >= CARDIO_TEMP_SCAN_MS) {
            s_dernier_scan_temp = maintenant;
            need_temp_scan = true;
        }
        if (s_cardio_mutex != NULL) {
            xSemaphoreGive(s_cardio_mutex);
        }

        float t_lue = -127.0f;
        float t_amb_lue = -127.0f;
        bool has_t_amb = false;

        if (need_temp_scan) {
            if (s_mlx_present) {
                float t_mlx = 0.0f;
                float t_amb = 0.0f;
                if (mlx90614_read_temp_reg(MLX90614_REG_TA, &t_amb) && t_amb > 5.0f && t_amb < 45.0f) {
                    t_amb_lue = t_amb;
                    has_t_amb = true;
                }
                if (mlx90614_read_temp_reg(MLX90614_REG_TOBJ1, &t_mlx) && t_mlx > 0.0f && t_mlx < 85.0f) {
                    t_lue = t_mlx;
                }
            }
            if (t_lue < 0.0f && s_ds18b20_present) {
                float t_ds = ds18b20_read_and_trigger();
                if (t_ds > -50.0f && t_ds < 85.0f) {
                    t_lue = t_ds;
                }
            }
        }

        /* Snapshot des donnees de diagnostic a journaliser hors mutex */
        bool do_diag = false;
        bool d_pouls_fiable = false;
        int d_bpm_stable = 0;
        float d_temp_stable = 0.0f;
        float diag_ac = 0.0f;
        int diag_ecart = 0;
        float diag_obj = 0.0f;
        float diag_amb = 0.0f;

        if (s_cardio_mutex != NULL) {
            xSemaphoreTake(s_cardio_mutex, portMAX_DELAY);
        }

        /* ===== 1. POULS : FILTRE ANTI-NEONS (20 ms) + CONTROLE DE REGULARITE ===== */
        if (has_bin) {
            float brut = (bin_actuel + s_bin_precedent) * 0.5f;
            s_bin_precedent = bin_actuel;

            s_dc = 0.94f * s_dc + 0.06f * brut;
            float ac = brut - s_dc;
            s_ac_lisse = 0.65f * s_ac_lisse + 0.35f * ac;

            s_enveloppe = s_enveloppe * 0.992f;
            float amp = fabsf(s_ac_lisse);
            if (amp > s_enveloppe) s_enveloppe = amp;
            if (s_enveloppe > 45.0f) s_enveloppe = 45.0f;

            float seuil_pic = clampf(s_enveloppe * 0.45f, CARDIO_SEUIL_POULS_MIN, 20.0f);

            if (s_ac_lisse > seuil_pic && !s_pic_en_cours) {
                s_pic_en_cours = true;
                uint32_t intervalle = maintenant - s_dernier_battement;

                if (intervalle > 428U && intervalle < 1360U) {
                    int bpm_instant = (int)(60000.0f / (float)intervalle);
                    s_historique_bpm[s_index_bpm] = bpm_instant;
                    s_index_bpm = (s_index_bpm + 1) % TAILLE_MOY_BPM;
                    if (s_nb_mesures_bpm < TAILLE_MOY_BPM) s_nb_mesures_bpm++;

                    int bpm_calc = 0;
                    int ecart_calc = 0;
                    s_pouls_fiable = calculer_bpm_fiable(s_historique_bpm, s_nb_mesures_bpm,
                                                         &bpm_calc, &ecart_calc);
                    s_ecart_bpm = ecart_calc;
                    if (s_pouls_fiable) {
                        s_bpm_stable = bpm_calc;
                    }
                    s_dernier_battement = maintenant;
                } else if (intervalle >= 1360U) {
                    s_dernier_battement = maintenant;
                }
            }

            if (s_ac_lisse < seuil_pic * 0.15f) {
                s_pic_en_cours = false;
            }

            bool ancien_doigt_pouls = s_doigt_pouls;
            s_doigt_pouls = (s_dernier_battement > 0) && ((maintenant - s_dernier_battement) < 3500U);
            if (!s_doigt_pouls && ancien_doigt_pouls) {
                s_pouls_fiable = false;
                s_bpm_stable = 0;
                s_nb_mesures_bpm = 0;
                s_index_bpm = 0;
                s_ecart_bpm = 0;
            }
        }

        /* ===== 2. TEMPERATURE : FILTRE MEDIAN + CALIBRATION ===== */
        if (need_temp_scan) {
            if (has_t_amb) {
                s_temp_ambiante = t_amb_lue;
            }
            if (t_lue > 0.0f) {
                s_temp_brute = t_lue;
                if (t_lue >= s_seuil_temp_dynamique) {
                    if (!s_doigt_temp) {
                        s_doigt_temp = true;
                        s_echantillons_chauffe = 0;
                    }
                    if (s_echantillons_chauffe < 1) {
                        s_echantillons_chauffe++;
                    } else {
                        float t_finale = 36.8f + (t_lue - CARDIO_TEMP_PEAU_REF) * CARDIO_COEFF_CORP;
                        if (t_finale >= 32.5f && t_finale <= 41.5f) {
                            s_historique_temp[s_index_temp] = t_finale;
                            s_index_temp = (s_index_temp + 1) % TAILLE_MOY_TEMP;
                            if (s_nb_mesures_temp < TAILLE_MOY_TEMP) {
                                s_nb_mesures_temp++;
                            }
                            s_temp_stable = moyenne_sans_extremes_float(s_historique_temp, s_nb_mesures_temp);
                        }
                    }
                } else if (s_doigt_temp) {
                    s_doigt_temp = false;
                    s_temp_stable = 0.0f;
                    s_nb_mesures_temp = 0;
                    s_index_temp = 0;
                    s_echantillons_chauffe = 0;
                }
            }
        }

        /* ===== 3. CONFIRMATION D'ALERTE SUR 5 SECONDES (ANTI-FAUSSE ALERTE) ===== */
        bool pouls_pret = (s_doigt_pouls && s_pouls_fiable);
        bool temp_prete = (s_doigt_temp && s_nb_mesures_temp >= 3);
        bool alerte_temp = (temp_prete && (s_temp_stable >= s_seuil_temp_max || s_temp_stable < s_seuil_temp_min));
        bool alerte_pouls = (pouls_pret && (s_bpm_stable < s_seuil_pouls_min || s_bpm_stable > s_seuil_pouls_max));

        s_alerte_instantanee = (alerte_temp || alerte_pouls);
        if (s_alerte_instantanee) {
            if (s_debut_alerte == 0) {
                s_debut_alerte = maintenant;
            } else if (!s_alerte_confirmee && (maintenant - s_debut_alerte) >= CARDIO_CONFIRM_MS) {
                s_alerte_confirmee = true;
            }
        } else {
            s_debut_alerte = 0;
            s_alerte_confirmee = false;
        }

        /* ===== 4. DIAGNOSTIC SERIE (1 seconde) ===== */
        if (maintenant - s_dernier_affichage >= CARDIO_DELAI_DIAG_MS) {
            s_dernier_affichage = maintenant;
            do_diag = true;

            d_pouls_fiable = s_pouls_fiable;
            d_bpm_stable = s_bpm_stable;
            d_temp_stable = s_temp_stable;
            diag_ac = s_ac_lisse;
            diag_ecart = s_ecart_bpm;
            diag_obj = s_temp_brute;
            diag_amb = s_temp_ambiante;
        }

        if (s_cardio_mutex != NULL) {
            xSemaphoreGive(s_cardio_mutex);
        }

        if (do_diag) {
            ESP_LOGI(CARDIO_TAG,
                     "[DIAG] Pouls_AC=%.1f BPM=%d (Fiable=%d Ecart=%d) | MLX_Obj=%.1fC MLX_Amb=%.1fC -> Affiche=%.1fC",
                     diag_ac, d_bpm_stable, d_pouls_fiable ? 1 : 0, diag_ecart,
                     diag_obj, diag_amb, d_temp_stable);
        }
    }
}
