#ifndef MQTT_CLIENT_TASK_H
#define MQTT_CLIENT_TASK_H

#include <stdbool.h>
#include "esp_err.h"

/**
 * @brief Initialise les files FreeRTOS MQTT (alertes prioritaires + derniere mesure).
 *        Ne fait rien si MQTT_ACTIF == 0.
 */
esp_err_t mqtt_fall_init(const char *session_id);

/**
 * @brief Demarre le client esp_mqtt et la tache de publication asynchrone.
 *        A appeler apres l'initialisation Wi-Fi. Ne fait rien si MQTT_ACTIF == 0.
 */
esp_err_t mqtt_fall_start(void);

/**
 * @brief Empile un evenement d'alerte JSON dans la file prioritaire MQTT.
 */
void mqtt_fall_enqueue_alert(const char *json_msg);

/**
 * @brief Met a jour la derniere mesure JSON dans la file MQTT (ecrase l'ancienne).
 */
void mqtt_fall_enqueue_measure(const char *json_msg);

#endif /* MQTT_CLIENT_TASK_H */
