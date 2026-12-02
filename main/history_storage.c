#include "history_storage.h"
#include "fall_config.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

/*
 * Historique des incidents stocke dans la NVS (partition "nvs" presente
 * dans la table de partitions par defaut d'ESP-IDF, aucune partition a gerer).
 *
 * Le tableau complet des evenements est garde en RAM et reecrit en un seul
 * "blob" NVS a chaque ajout. Seuls les HISTORY_MAX_EVENTS derniers
 * evenements sont conserves (les plus anciens sont supprimes).
 */

static const char *HIST_TAG = "HISTORIQUE";

typedef struct {
    char session[12];
    uint32_t incident_num;
    char evenement[24];
    char niveau[16];
    char cause[28];
    float angle_deg;
    uint32_t uptime_ms;
} history_event_t;

static history_event_t s_events[HISTORY_MAX_EVENTS];
static uint32_t s_count = 0;

static bool s_history_available = false;
static SemaphoreHandle_t s_history_mutex = NULL;

static void copy_str(char *dst, size_t dst_size, const char *src) {
    strncpy(dst, src != NULL ? src : "", dst_size - 1);
    dst[dst_size - 1] = '\0';
}

/* Ecrit le compteur et le tableau des evenements dans la NVS */
static esp_err_t save_to_nvs(void) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(HISTORY_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_u32(handle, "count", s_count);
    if (err == ESP_OK) {
        if (s_count > 0) {
            err = nvs_set_blob(handle, "events", s_events, s_count * sizeof(history_event_t));
        } else {
            esp_err_t e = nvs_erase_key(handle, "events");
            err = (e == ESP_ERR_NVS_NOT_FOUND) ? ESP_OK : e;
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }

    nvs_close(handle);
    return err;
}

/* Recharge l'historique sauvegarde (s'il existe) */
static void load_from_nvs(void) {
    s_count = 0;

    nvs_handle_t handle;
    if (nvs_open(HISTORY_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return; /* Premier demarrage : rien n'a encore ete enregistre */
    }

    uint32_t count = 0;
    size_t size = sizeof(s_events);
    if (nvs_get_u32(handle, "count", &count) == ESP_OK &&
        count <= HISTORY_MAX_EVENTS &&
        nvs_get_blob(handle, "events", s_events, &size) == ESP_OK &&
        size == count * sizeof(history_event_t)) {
        s_count = count;
    }

    nvs_close(handle);
}

bool history_storage_init(void) {
    if (s_history_mutex == NULL) {
        s_history_mutex = xSemaphoreCreateMutex();
    }

    /* Initialisation NVS (sans effet si deja faite) */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        ret = nvs_flash_init();
    }
    if (ret != ESP_OK) {
        ESP_LOGE(HIST_TAG, "Echec initialisation NVS (%s).", esp_err_to_name(ret));
        s_history_available = false;
        return false;
    }

    load_from_nvs();
    s_history_available = true;
    ESP_LOGI(HIST_TAG, "Historique NVS pret (%lu / %d evenements).",
             (unsigned long)s_count, HISTORY_MAX_EVENTS);
    return true;
}

bool history_storage_is_available(void) {
    return s_history_available;
}

esp_err_t history_storage_append(
    const char *session,
    uint32_t incident_num,
    const char *event_type,
    const char *level,
    const char *cause,
    float angle_deg,
    uint32_t uptime_ms
) {
    if (!s_history_available) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_history_mutex != NULL && xSemaphoreTake(s_history_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    /* Historique plein : on supprime le plus ancien evenement */
    if (s_count >= HISTORY_MAX_EVENTS) {
        memmove(&s_events[0], &s_events[1], (HISTORY_MAX_EVENTS - 1) * sizeof(history_event_t));
        s_count = HISTORY_MAX_EVENTS - 1;
    }

    history_event_t *e = &s_events[s_count];
    memset(e, 0, sizeof(*e));
    copy_str(e->session, sizeof(e->session), session);
    e->incident_num = incident_num;
    copy_str(e->evenement, sizeof(e->evenement), event_type);
    copy_str(e->niveau, sizeof(e->niveau), level);
    copy_str(e->cause, sizeof(e->cause), cause);
    e->angle_deg = angle_deg;
    e->uptime_ms = uptime_ms;
    s_count++;

    esp_err_t result = save_to_nvs();
    if (result != ESP_OK) {
        ESP_LOGE(HIST_TAG, "Erreur ecriture NVS (%s).", esp_err_to_name(result));
    } else {
        ESP_LOGI(HIST_TAG, "Historique mis a jour.");
    }

    if (s_history_mutex != NULL) {
        xSemaphoreGive(s_history_mutex);
    }
    return result;
}

esp_err_t history_storage_stream_json(history_chunk_cb_t send_chunk, void *ctx) {
    if (!s_history_available) {
        return ESP_ERR_INVALID_STATE;
    }
    if (send_chunk == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_history_mutex != NULL && xSemaphoreTake(s_history_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = send_chunk("[", 1, ctx);
    char line[256];

    for (uint32_t i = 0; i < s_count && err == ESP_OK; i++) {
        const history_event_t *e = &s_events[i];
        int len = snprintf(
            line, sizeof(line),
            "%s{\"incident_id\":\"%s-%lu\","
            "\"evenement\":\"%s\","
            "\"niveau\":\"%s\","
            "\"cause\":\"%s\","
            "\"angle_deg\":%.1f,"
            "\"uptime_ms\":%lu}",
            (i > 0) ? "," : "",
            e->session, (unsigned long)e->incident_num,
            e->evenement, e->niveau, e->cause,
            e->angle_deg, (unsigned long)e->uptime_ms
        );
        if (len > 0) {
            err = send_chunk(line, strlen(line), ctx);
        }
    }

    if (err == ESP_OK) {
        err = send_chunk("]", 1, ctx);
    }

    if (s_history_mutex != NULL) {
        xSemaphoreGive(s_history_mutex);
    }
    return err;
}

esp_err_t history_storage_reset(void) {
    if (!s_history_available) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_history_mutex != NULL && xSemaphoreTake(s_history_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    s_count = 0;
    esp_err_t result = save_to_nvs();
    if (result != ESP_OK) {
        ESP_LOGE(HIST_TAG, "Reinitialisation impossible (%s).", esp_err_to_name(result));
    } else {
        ESP_LOGI(HIST_TAG, "Historique reinitialise.");
    }

    if (s_history_mutex != NULL) {
        xSemaphoreGive(s_history_mutex);
    }
    return result;
}
