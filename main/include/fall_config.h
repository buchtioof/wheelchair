#ifndef FALL_CONFIG_H
#define FALL_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

/* ============================================================================
 * Configuration materielle - Detection de chute (issus de Fauteuil_Roulant.ino)
 * ============================================================================ */

/* Bus I2C des capteurs FXOS8700 (accelerometre) et FXAS21002C (gyroscope) */
#define IMU_I2C_PORT            0
#define IMU_I2C_SDA_GPIO        21
#define IMU_I2C_SCL_GPIO        22
#define IMU_I2C_FREQ_HZ         100000
#define IMU_I2C_TIMEOUT_MS      100

/* Adresses I2C par defaut (carte Adafruit Precision NXP 9-DOF) */
#define FXOS8700_I2C_ADDR       0x1F
#define FXAS21002C_I2C_ADDR     0x21

/* Signalisation locale (ne rentrent pas en conflit avec GPS GPIO 4/5/18) */
#define FALL_BUZZER_GPIO        25
#define FALL_LED_ROUGE_GPIO     26
#define FALL_BUZZER_FREQ_HZ     2000

/* ============================================================================
 * Seuils et temporisations de detection de chute
 * ============================================================================ */

#define SEUIL_ANGLE             45.0f   /* degres */
#define ANGLE_REDRESSE          35.0f   /* degres */
#define SEUIL_AVERTISSEMENT     30.0f   /* degres (affichage interface web) */
#define SEUIL_CHOC_G            3.0f    /* g */
#define SEUIL_ROTATION_REPOS    8.0f    /* deg/s */

#define DUREE_BASCULEMENT_MS    2000U
#define DUREE_IMMOBILITE_MS     2000U
#define FENETRE_CHOC_MS         5000U
#define DELAI_REDRESSEMENT_MS   10000U
#define DUREE_CONFIRM_RETOUR_MS 300U

#define INTERVALLE_TELEMETRIE_MS 5000U
#define INTERVALLE_AFFICHAGE_MS  500U
#define PERIODE_BOUCLE_IMU_MS    10U

/* ============================================================================
 * Stockage de l'historique (partition SPIFFS)
 * ============================================================================ */

#define HISTORY_PARTITION_LABEL "spiffs"
#define HISTORY_BASE_PATH       "/spiffs"
#ifndef HISTORY_FILE_PATH
#define HISTORY_FILE_PATH       "/spiffs/historique.jsonl"
#endif

/* ============================================================================
 * Configuration MQTT (passer MQTT_ACTIF a 1 lorsque votre broker est pret)
 * ============================================================================ */

#ifndef MQTT_ACTIF
#define MQTT_ACTIF              0
#endif

/* Remplacer par l'IP de votre Raspberry Pi / broker MQTT */
#define MQTT_SERVEUR            "10.20.109.15"
#define MQTT_PORT               1883

#define MQTT_UTILISATEUR        "fauteuil"
#define MQTT_MDP                "A_REMPLACER"

#define TOPIC_MESURES           "fauteuil/01/chute/mesures"
#define TOPIC_ALERTES           "fauteuil/01/chute/alertes"
#define TOPIC_STATUT            "fauteuil/01/chute/statut"

#define MQTT_HEARTBEAT_MS       15000U
#define MQTT_MSG_MAX_LEN        320
#define MQTT_ALERT_QUEUE_LEN    16

#endif /* FALL_CONFIG_H */
