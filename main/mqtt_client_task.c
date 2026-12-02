#include "mqtt_client_task.h"
#include "fall_config.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_timer.h"

#if MQTT_ACTIF
#include "mqtt_client.h"
#endif

static const char *MQTT_TAG = "MQTT_CHUTE";

static char s_session_id[16] = "00000000";

#if MQTT_ACTIF
typedef struct {
    char texte[MQTT_MSG_MAX_LEN];
} fall_mqtt_msg_t;

static QueueHandle_t s_alert_queue = NULL;
static QueueHandle_t s_measure_queue = NULL;
static esp_mqtt_client_handle_t s_mqtt_client = NULL;
static volatile bool s_mqtt_connected = false;
static volatile uint32_t s_last_status_ms = 0;

static uint32_t get_uptime_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data) {
    (void)handler_args;
    (void)base;
    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;
    (void)event;

    switch ((esp_mqtt_event_id_t)event_id) {
        case MQTT_EVENT_CONNECTED:
            ESP_LOGI(MQTT_TAG, "MQTT connecte.");
            s_mqtt_connected = true;
            if (esp_mqtt_client_publish(s_mqtt_client, TOPIC_STATUT, "en_ligne", 0, 1, 1) >= 0) {
                s_last_status_ms = get_uptime_ms();
            }
            break;

        case MQTT_EVENT_DISCONNECTED:
            ESP_LOGW(MQTT_TAG, "MQTT deconnecte.");
            s_mqtt_connected = false;
            break;

        case MQTT_EVENT_ERROR:
            ESP_LOGE(MQTT_TAG, "Erreur MQTT (type=%d).",
                     event && event->error_handle ? (int)event->error_handle->error_type : -1);
            break;

        default:
            break;
    }
}

static void mqtt_publish_task(void *pvParameters) {
    (void)pvParameters;
    fall_mqtt_msg_t msg;

    while (1) {
        if (s_mqtt_connected && s_mqtt_client != NULL) {
            /* Les alertes passent avant les mesures (identique a tacheReseau du .ino) */
            if (s_alert_queue != NULL && xQueuePeek(s_alert_queue, &msg, 0) == pdTRUE) {
                if (esp_mqtt_client_publish(s_mqtt_client, TOPIC_ALERTES, msg.texte, 0, 1, 0) >= 0) {
                    xQueueReceive(s_alert_queue, &msg, 0);
                }
            } else if (s_measure_queue != NULL && xQueueReceive(s_measure_queue, &msg, 0) == pdTRUE) {
                esp_mqtt_client_publish(s_mqtt_client, TOPIC_MESURES, msg.texte, 0, 0, 0);
            }

            uint32_t now = get_uptime_ms();
            if (now - s_last_status_ms >= MQTT_HEARTBEAT_MS) {
                if (esp_mqtt_client_publish(s_mqtt_client, TOPIC_STATUT, "en_ligne", 0, 1, 1) >= 0) {
                    s_last_status_ms = now;
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
#endif /* MQTT_ACTIF */

esp_err_t mqtt_fall_init(const char *session_id) {
    if (session_id != NULL) {
        strncpy(s_session_id, session_id, sizeof(s_session_id) - 1);
        s_session_id[sizeof(s_session_id) - 1] = '\0';
    }

#if !MQTT_ACTIF
    ESP_LOGI(MQTT_TAG, "MQTT desactive (MQTT_ACTIF=0 dans fall_config.h).");
    return ESP_OK;
#else
    if (s_alert_queue == NULL) {
        s_alert_queue = xQueueCreate(MQTT_ALERT_QUEUE_LEN, sizeof(fall_mqtt_msg_t));
    }
    if (s_measure_queue == NULL) {
        s_measure_queue = xQueueCreate(1, sizeof(fall_mqtt_msg_t));
    }

    if (s_alert_queue == NULL || s_measure_queue == NULL) {
        ESP_LOGE(MQTT_TAG, "ERREUR : creation des files MQTT impossible.");
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
#endif
}

esp_err_t mqtt_fall_start(void) {
#if !MQTT_ACTIF
    return ESP_OK;
#else
    if (s_mqtt_client != NULL) {
        return ESP_OK;
    }

    static char broker_uri[128];
    static char client_id[48];
    snprintf(broker_uri, sizeof(broker_uri), "mqtt://%s:%u", MQTT_SERVEUR, (unsigned)MQTT_PORT);
    snprintf(client_id, sizeof(client_id), "fauteuil01-chute-%s", s_session_id);

    const bool has_user = (strlen(MQTT_UTILISATEUR) > 0);

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = broker_uri,
        .credentials.client_id = client_id,
        .credentials.username = has_user ? MQTT_UTILISATEUR : NULL,
        .credentials.authentication.password = has_user ? MQTT_MDP : NULL,
        .session.keepalive = 15,
        .session.last_will = {
            .topic = TOPIC_STATUT,
            .msg = "hors_ligne",
            .msg_len = sizeof("hors_ligne") - 1,
            .qos = 1,
            .retain = 1,
        },
        .network.reconnect_timeout_ms = 5000,
        .network.timeout_ms = 2000,
        .buffer.size = 512,
    };
#else
    esp_mqtt_client_config_t mqtt_cfg = {
        .uri = broker_uri,
        .client_id = client_id,
        .username = has_user ? MQTT_UTILISATEUR : NULL,
        .password = has_user ? MQTT_MDP : NULL,
        .keepalive = 15,
        .lwt_topic = TOPIC_STATUT,
        .lwt_msg = "hors_ligne",
        .lwt_msg_len = sizeof("hors_ligne") - 1,
        .lwt_qos = 1,
        .lwt_retain = 1,
        .reconnect_timeout_ms = 5000,
        .network_timeout_ms = 2000,
        .buffer_size = 512,
    };
#endif

    s_mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    if (s_mqtt_client == NULL) {
        ESP_LOGE(MQTT_TAG, "ERREUR : initialisation esp_mqtt_client echouee.");
        return ESP_FAIL;
    }

    esp_err_t err = esp_mqtt_client_register_event(
        s_mqtt_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL
    );
    if (err != ESP_OK) {
        return err;
    }

    err = esp_mqtt_client_start(s_mqtt_client);
    if (err != ESP_OK) {
        return err;
    }

    if (xTaskCreate(mqtt_publish_task, "mqtt_chute", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(MQTT_TAG, "ERREUR : creation tache mqtt_chute impossible.");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(MQTT_TAG, "Client MQTT demarre vers %s.", broker_uri);
    return ESP_OK;
#endif
}

void mqtt_fall_enqueue_alert(const char *json_msg) {
#if MQTT_ACTIF
    if (s_alert_queue == NULL || json_msg == NULL) {
        return;
    }
    fall_mqtt_msg_t msg;
    strncpy(msg.texte, json_msg, sizeof(msg.texte) - 1);
    msg.texte[sizeof(msg.texte) - 1] = '\0';

    if (xQueueSend(s_alert_queue, &msg, 0) != pdTRUE) {
        ESP_LOGW(MQTT_TAG, "File MQTT pleine : evenement non memorise.");
    }
#else
    (void)json_msg;
#endif
}

void mqtt_fall_enqueue_measure(const char *json_msg) {
#if MQTT_ACTIF
    if (s_measure_queue == NULL || json_msg == NULL) {
        return;
    }
    fall_mqtt_msg_t msg;
    strncpy(msg.texte, json_msg, sizeof(msg.texte) - 1);
    msg.texte[sizeof(msg.texte) - 1] = '\0';

    xQueueOverwrite(s_measure_queue, &msg);
#else
    (void)json_msg;
#endif
}
