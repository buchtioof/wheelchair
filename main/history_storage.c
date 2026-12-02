#include "history_storage.h"
#include "fall_config.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_spiffs.h"

static const char *HIST_TAG = "HISTORIQUE";

static bool s_history_available = false;
static SemaphoreHandle_t s_history_mutex = NULL;

bool history_storage_init(void) {
    if (s_history_mutex == NULL) {
        s_history_mutex = xSemaphoreCreateMutex();
    }

    ESP_LOGI(HIST_TAG, "===== DIAGNOSTIC MEMOIRE =====");

    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA,
        ESP_PARTITION_SUBTYPE_DATA_SPIFFS,
        HISTORY_PARTITION_LABEL
    );

    if (partition == NULL) {
        s_history_available = false;
        ESP_LOGE(HIST_TAG, "ERREUR : aucune partition SPIFFS '%s' trouvee !", HISTORY_PARTITION_LABEL);
        ESP_LOGI(HIST_TAG, "===== FIN DIAGNOSTIC =====");
        return false;
    }

    ESP_LOGI(HIST_TAG, "Partition SPIFFS trouvee ! Taille : %lu octets", (unsigned long)partition->size);

    esp_vfs_spiffs_conf_t conf = {
        .base_path = HISTORY_BASE_PATH,
        .partition_label = HISTORY_PARTITION_LABEL,
        .max_files = 4,
        .format_if_mount_failed = true,
    };

    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret != ESP_OK) {
        s_history_available = false;
        ESP_LOGE(HIST_TAG, "Echec initialisation SPIFFS (%s).", esp_err_to_name(ret));
        ESP_LOGI(HIST_TAG, "===== FIN DIAGNOSTIC =====");
        return false;
    }

    size_t total = 0, used = 0;
    if (esp_spiffs_info(HISTORY_PARTITION_LABEL, &total, &used) == ESP_OK) {
        ESP_LOGI(HIST_TAG, "SPIFFS initialise et pret ! (%u / %u octets utilises)",
                 (unsigned)used, (unsigned)total);
    } else {
        ESP_LOGI(HIST_TAG, "SPIFFS initialise et pret !");
    }

    s_history_available = true;
    ESP_LOGI(HIST_TAG, "===== FIN DIAGNOSTIC =====");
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

    esp_err_t result = ESP_OK;
    FILE *f = fopen(HISTORY_FILE_PATH, "a");
    if (f == NULL) {
        ESP_LOGE(HIST_TAG, "Erreur ouverture historique (%s).", HISTORY_FILE_PATH);
        result = ESP_FAIL;
    } else {
        int written = fprintf(
            f,
            "{\"incident_id\":\"%s-%lu\","
            "\"evenement\":\"%s\","
            "\"niveau\":\"%s\","
            "\"cause\":\"%s\","
            "\"angle_deg\":%.1f,"
            "\"uptime_ms\":%lu}\n",
            session,
            (unsigned long)incident_num,
            event_type,
            level,
            cause,
            angle_deg,
            (unsigned long)uptime_ms
        );
        fclose(f);

        if (written < 0) {
            ESP_LOGE(HIST_TAG, "Erreur ecriture historique.");
            result = ESP_FAIL;
        } else {
            ESP_LOGI(HIST_TAG, "Historique mis a jour.");
        }
    }

    if (s_history_mutex != NULL) {
        xSemaphoreGive(s_history_mutex);
    }
    return result;
}

static char *trim_whitespace(char *str) {
    while (*str != '\0' && isspace((unsigned char)*str)) {
        str++;
    }
    size_t len = strlen(str);
    while (len > 0 && isspace((unsigned char)str[len - 1])) {
        str[--len] = '\0';
    }
    return str;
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

    FILE *f = fopen(HISTORY_FILE_PATH, "r");
    if (f == NULL) {
        if (s_history_mutex != NULL) {
            xSemaphoreGive(s_history_mutex);
        }
        return send_chunk("[]", 2, ctx);
    }

    esp_err_t err = send_chunk("[", 1, ctx);
    bool first = true;
    char line[384];

    while (err == ESP_OK && fgets(line, sizeof(line), f) != NULL) {
        char *trimmed = trim_whitespace(line);
        size_t len = strlen(trimmed);
        if (len == 0) {
            continue;
        }
        if (!first) {
            err = send_chunk(",", 1, ctx);
            if (err != ESP_OK) {
                break;
            }
        }
        err = send_chunk(trimmed, len, ctx);
        first = false;
    }

    fclose(f);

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

    esp_err_t result = ESP_OK;
    if (unlink(HISTORY_FILE_PATH) != 0 && errno != ENOENT) {
        ESP_LOGE(HIST_TAG, "Suppression impossible (%d).", errno);
        result = ESP_FAIL;
    } else {
        ESP_LOGI(HIST_TAG, "Historique reinitialise.");
    }

    if (s_history_mutex != NULL) {
        xSemaphoreGive(s_history_mutex);
    }
    return result;
}
