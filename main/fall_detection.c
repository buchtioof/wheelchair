#include "fall_detection.h"
#include "fall_config.h"
#include "history_storage.h"
#include "mqtt_client_task.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
#include "esp_random.h"
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846f
#endif

static const char *FALL_TAG = "CHUTE";

#define BUZZER_LEDC_MODE        LEDC_LOW_SPEED_MODE
#define BUZZER_LEDC_TIMER       LEDC_TIMER_0
#define BUZZER_LEDC_CHANNEL     LEDC_CHANNEL_0
#define BUZZER_LEDC_RESOLUTION  LEDC_TIMER_10_BIT
#define BUZZER_LEDC_DUTY_ON     512 /* 50% de 1024 */

/* Protection d'acces concurrent entre fall_detection_task, http_server et serial_cmd_task */
static SemaphoreHandle_t s_state_mutex = NULL;

/* Donnees partagees avec l'interface web */
static float s_angle_actuel = 0.0f;
static float s_angle_lateral_actuel = 0.0f;
static float s_acceleration_g_actuelle = 0.0f;
static float s_rotation_dps_actuelle = 0.0f;

/* Identifiant de session et compteur d'incidents */
static char s_session[12] = "00000000";
static uint32_t s_numero_incident = 0;

/* Machine a etats de detection de chute */
static bool s_temporisation_angle = false;
static bool s_choc_en_attente = false;
static bool s_immobilite_en_cours = false;

static bool s_alerte_active = false;
static bool s_inclinaison_observee = false;
static bool s_retour_en_cours = false;

static uint32_t s_debut_angle = 0;
static uint32_t s_instant_choc = 0;
static uint32_t s_debut_immobilite = 0;
static uint32_t s_instant_alerte = 0;
static uint32_t s_debut_retour = 0;
static uint32_t s_dernier_envoi = 0;
static uint32_t s_dernier_affichage = 0;

static const char *s_cause_alerte = "aucune";

static uint32_t uptime_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static void signal_local_init(void) {
    gpio_reset_pin(FALL_LED_ROUGE_GPIO);
    gpio_set_direction(FALL_LED_ROUGE_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(FALL_LED_ROUGE_GPIO, 0);

    ledc_timer_config_t timer_conf = {
        .speed_mode = BUZZER_LEDC_MODE,
        .duty_resolution = BUZZER_LEDC_RESOLUTION,
        .timer_num = BUZZER_LEDC_TIMER,
        .freq_hz = FALL_BUZZER_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&timer_conf);

    ledc_channel_config_t channel_conf = {
        .gpio_num = FALL_BUZZER_GPIO,
        .speed_mode = BUZZER_LEDC_MODE,
        .channel = BUZZER_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = BUZZER_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    ledc_channel_config(&channel_conf);
}

static void signal_local(bool actif) {
    gpio_set_level(FALL_LED_ROUGE_GPIO, actif ? 1 : 0);
    ledc_set_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL, actif ? BUZZER_LEDC_DUTY_ON : 0);
    ledc_update_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL);
}

static void emettre_evenement(const char *etat, const char *niveau,
                              const char *cause, float angle, uint32_t now_ms) {
    char texte[MQTT_MSG_MAX_LEN];

    snprintf(
        texte, sizeof(texte),
        "{\"module\":\"chute\","
        "\"incident\":\"%s-%lu\","
        "\"uptime_ms\":%lu,"
        "\"etat\":\"%s\","
        "\"niveau\":\"%s\","
        "\"cause\":\"%s\","
        "\"angle_deg\":%.1f}",
        s_session, (unsigned long)s_numero_incident, (unsigned long)now_ms,
        etat, niveau, cause, angle
    );

    ESP_LOGW(FALL_TAG, "%s", texte);
    mqtt_fall_enqueue_alert(texte);
}

static void declencher_locked(const char *cause, float angle, uint32_t now_ms) {
    if (s_alerte_active) {
        return;
    }

    s_numero_incident++;
    s_alerte_active = true;
    s_instant_alerte = now_ms;
    s_cause_alerte = cause;

    s_inclinaison_observee = (fabsf(angle) > SEUIL_ANGLE);
    s_retour_en_cours = false;
    s_choc_en_attente = false;
    s_immobilite_en_cours = false;

    signal_local(true);

    history_storage_append(
        s_session, s_numero_incident,
        "declenchee", "critique", s_cause_alerte,
        angle, now_ms
    );

    emettre_evenement("declenchee", "critique", s_cause_alerte, angle, now_ms);
}

static const char *calculer_etat_locked(void) {
    if (s_alerte_active) {
        if (strcmp(s_cause_alerte, "basculement_lateral") == 0) {
            return "chute_laterale";
        }
        if (strcmp(s_cause_alerte, "basculement_avant_arriere") == 0) {
            return "chute_avant_arriere";
        }
        return "chute";
    }

    float max_incl = fmaxf(fabsf(s_angle_actuel), fabsf(s_angle_lateral_actuel));
    if (max_incl >= SEUIL_AVERTISSEMENT) {
        return "avertissement";
    }

    return "normal";
}

esp_err_t fall_detection_init(void) {
    if (s_state_mutex == NULL) {
        s_state_mutex = xSemaphoreCreateMutex();
        if (s_state_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    signal_local_init();
    signal_local(false);

    snprintf(s_session, sizeof(s_session), "%08lx", (unsigned long)esp_random());

    s_angle_actuel = 0.0f;
    s_angle_lateral_actuel = 0.0f;
    s_acceleration_g_actuelle = 0.0f;
    s_rotation_dps_actuelle = 0.0f;
    s_numero_incident = 0;

    s_temporisation_angle = false;
    s_choc_en_attente = false;
    s_immobilite_en_cours = false;
    s_alerte_active = false;
    s_inclinaison_observee = false;
    s_retour_en_cours = false;
    s_cause_alerte = "aucune";
    s_dernier_envoi = 0;
    s_dernier_affichage = 0;

    ESP_LOGI(FALL_TAG, "Session chute initialisee : %s", s_session);
    return ESP_OK;
}

const char *fall_detection_get_session(void) {
    return s_session;
}

void fall_detection_get_snapshot(fall_telemetry_t *out) {
    if (out == NULL) {
        return;
    }

    if (s_state_mutex != NULL) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    }

    out->angle_deg = s_angle_actuel;
    out->angle_lateral_deg = s_angle_lateral_actuel;
    out->acceleration_g = s_acceleration_g_actuelle;
    out->rotation_dps = s_rotation_dps_actuelle;
    out->alerte_active = s_alerte_active;
    out->etat = calculer_etat_locked();

    if (s_state_mutex != NULL) {
        xSemaphoreGive(s_state_mutex);
    }
}

bool fall_detection_manual_rearm(void) {
    bool rearmed = false;

    if (s_state_mutex != NULL) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    }

    if (s_alerte_active) {
        uint32_t now_ms = uptime_ms();

        emettre_evenement("rearmement_manuel", "critique",
                          s_cause_alerte, s_angle_actuel, now_ms);

        history_storage_append(
            s_session, s_numero_incident,
            "rearmement_manuel", "critique", s_cause_alerte,
            s_angle_actuel, now_ms
        );

        signal_local(false);
        s_alerte_active = false;
        s_temporisation_angle = false;
        s_choc_en_attente = false;
        s_immobilite_en_cours = false;
        s_retour_en_cours = false;
        rearmed = true;
    }

    if (s_state_mutex != NULL) {
        xSemaphoreGive(s_state_mutex);
    }

    return rearmed;
}

void fall_detection_process_sample(const imu_accel_t *accel, const imu_gyro_t *gyro, uint32_t now_ms) {
    if (accel == NULL || gyro == NULL) {
        return;
    }

    float ax = accel->x;
    float ay = accel->y;
    float az = accel->z;

    float norme = sqrtf(ax * ax + ay * ay + az * az);

    if (s_state_mutex != NULL) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    }

    if (norme < 0.1f) {
        s_temporisation_angle = false;
        s_immobilite_en_cours = false;
        s_retour_en_cours = false;
        if (s_state_mutex != NULL) {
            xSemaphoreGive(s_state_mutex);
        }
        return;
    }

    float acceleration_g = norme / 9.80665f;

    /* Inclinaison avant / arriere (axe Y oriente vers l'avant) */
    float angle = atan2f(ay, sqrtf(ax * ax + az * az)) * 180.0f / (float)M_PI;

    /* Inclinaison laterale gauche / droite */
    float angle_lateral = atan2f(ax, sqrtf(ay * ay + az * az)) * 180.0f / (float)M_PI;

    /* Plus grande inclinaison detectee */
    float inclinaison = fmaxf(fabsf(angle), fabsf(angle_lateral));

    float gx = gyro->x;
    float gy = gyro->y;
    float gz = gyro->z;
    float rotation_dps = sqrtf(gx * gx + gy * gy + gz * gz) * 180.0f / (float)M_PI;

    /* Mise a jour des donnees accessibles par le serveur web */
    s_angle_actuel = angle;
    s_angle_lateral_actuel = angle_lateral;
    s_acceleration_g_actuelle = acceleration_g;
    s_rotation_dps_actuelle = rotation_dps;

    bool immobile =
        (acceleration_g >= 0.9f) &&
        (acceleration_g <= 1.1f) &&
        (rotation_dps < SEUIL_ROTATION_REPOS);

    if (!s_alerte_active) {
        /* Methode 1 : basculement prolonge */
        if (inclinaison > SEUIL_ANGLE) {
            if (!s_temporisation_angle) {
                s_temporisation_angle = true;
                s_debut_angle = now_ms;
            }

            if (now_ms - s_debut_angle > DUREE_BASCULEMENT_MS) {
                if (fabsf(angle_lateral) > fabsf(angle)) {
                    declencher_locked("basculement_lateral", angle_lateral, now_ms);
                } else {
                    declencher_locked("basculement_avant_arriere", angle, now_ms);
                }
            }
        } else {
            s_temporisation_angle = false;
        }

        /* Methode 2 : choc puis immobilite */
        if (!s_alerte_active) {
            if (acceleration_g > SEUIL_CHOC_G) {
                if (!s_choc_en_attente) {
                    s_choc_en_attente = true;
                    s_instant_choc = now_ms;
                    ESP_LOGI(FALL_TAG, "Choc : recherche d'immobilite.");
                }
                s_immobilite_en_cours = false;
            }

            if (s_choc_en_attente) {
                if (now_ms - s_instant_choc > FENETRE_CHOC_MS) {
                    s_choc_en_attente = false;
                    s_immobilite_en_cours = false;
                    ESP_LOGI(FALL_TAG, "Choc non confirme.");
                } else if (immobile) {
                    if (!s_immobilite_en_cours) {
                        s_immobilite_en_cours = true;
                        s_debut_immobilite = now_ms;
                    }

                    if (now_ms - s_debut_immobilite >= DUREE_IMMOBILITE_MS) {
                        declencher_locked("choc_immobilite", angle, now_ms);
                    }
                } else {
                    s_immobilite_en_cours = false;
                }
            }
        }
    }

    /* Une alerte de choc peut survenir alors que le fauteuil
     * est deja horizontal : ne pas l'annuler automatiquement. */
    if (s_alerte_active) {
        if (inclinaison > SEUIL_ANGLE) {
            s_inclinaison_observee = true;
        }

        if (s_inclinaison_observee &&
            inclinaison < ANGLE_REDRESSE && immobile) {
            if (!s_retour_en_cours) {
                s_retour_en_cours = true;
                s_debut_retour = now_ms;
            }

            /* Confirmation pendant 300 ms pour eviter les oscillations */
            if (now_ms - s_debut_retour >= DUREE_CONFIRM_RETOUR_MS) {
                bool rapide = (now_ms - s_instant_alerte <= DELAI_REDRESSEMENT_MS);
                const char *evt = rapide ? "fausse_alerte" : "redressement_tardif";
                const char *niv = rapide ? "avertissement" : "critique";

                history_storage_append(
                    s_session, s_numero_incident,
                    evt, niv, s_cause_alerte,
                    angle, now_ms
                );

                emettre_evenement(evt, niv, s_cause_alerte, angle, now_ms);

                signal_local(false);
                s_alerte_active = false;
                s_temporisation_angle = false;
                s_retour_en_cours = false;
            }
        } else {
            s_retour_en_cours = false;
        }
    }

    /* Envoi periodique des mesures JSON toutes les 5 s */
    if (now_ms - s_dernier_envoi >= INTERVALLE_TELEMETRIE_MS) {
        s_dernier_envoi = now_ms;

        char texte[MQTT_MSG_MAX_LEN];
        snprintf(
            texte, sizeof(texte),
            "{\"module\":\"chute\","
            "\"session\":\"%s\","
            "\"uptime_ms\":%lu,"
            "\"angle_deg\":%.1f,"
            "\"acceleration_g\":%.2f,"
            "\"rotation_dps\":%.1f,"
            "\"alerte_active\":%s}",
            s_session, (unsigned long)now_ms, angle,
            acceleration_g, rotation_dps,
            s_alerte_active ? "true" : "false"
        );

        ESP_LOGI(FALL_TAG, "%s", texte);
        mqtt_fall_enqueue_measure(texte);
    }

    /* Affichage console toutes les 500 ms */
    if (now_ms - s_dernier_affichage >= INTERVALLE_AFFICHAGE_MS) {
        s_dernier_affichage = now_ms;
        ESP_LOGI(FALL_TAG, "Angle : %.1f deg | Lat : %.1f deg | Accel : %.2f g | Rotation : %.1f deg/s",
                 angle, angle_lateral, acceleration_g, rotation_dps);
    }

    if (s_state_mutex != NULL) {
        xSemaphoreGive(s_state_mutex);
    }
}

void fall_detection_task(void *pvParameters) {
    (void)pvParameters;

    /* Delai de stabilisation materielle au demarrage (identique a delay(1000) dans setup()) */
    vTaskDelay(pdMS_TO_TICKS(1000));

    while (imu_sensors_init() != ESP_OK) {
        ESP_LOGE(FALL_TAG, "ERREUR : un capteur IMU (FXOS8700 / FXAS21002C) n'est pas detecte.");
        /* Clignotement de la LED rouge toutes les 200 ms pendant 5 s avant nouvelle tentative,
         * sans bloquer le GPS ni le serveur web */
        for (int i = 0; i < 12; i++) {
            gpio_set_level(FALL_LED_ROUGE_GPIO, 1);
            vTaskDelay(pdMS_TO_TICKS(200));
            gpio_set_level(FALL_LED_ROUGE_GPIO, 0);
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }

    ESP_LOGI(FALL_TAG, "Detection de chute prete.");
    ESP_LOGI(FALL_TAG, "Envoyer 'r' sur le moniteur serie pour rearmer manuellement une alerte.");

    while (1) {
        imu_accel_t accel;
        imu_gyro_t gyro;

        if (imu_sensors_read(&accel, &gyro) != ESP_OK) {
            if (s_state_mutex != NULL) {
                xSemaphoreTake(s_state_mutex, portMAX_DELAY);
            }
            s_temporisation_angle = false;
            s_choc_en_attente = false;
            s_immobilite_en_cours = false;
            s_retour_en_cours = false;
            if (s_state_mutex != NULL) {
                xSemaphoreGive(s_state_mutex);
            }

            ESP_LOGE(FALL_TAG, "ERREUR de lecture des capteurs IMU.");
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        fall_detection_process_sample(&accel, &gyro, uptime_ms());
        vTaskDelay(pdMS_TO_TICKS(PERIODE_BOUCLE_IMU_MS));
    }
}

void serial_cmd_task(void *pvParameters) {
    (void)pvParameters;

    while (1) {
        int ch = fgetc(stdin);
        if (ch == 'r' || ch == 'R') {
            if (fall_detection_manual_rearm()) {
                ESP_LOGI(FALL_TAG, "Alerte rearmee manuellement depuis la console serie.");
            }
        } else if (ch == EOF) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
}
