#ifndef HISTORY_STORAGE_H
#define HISTORY_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/**
 * @brief Callback utilise pour diffuser les morceaux du tableau JSON de l'historique.
 */
typedef esp_err_t (*history_chunk_cb_t)(const char *data, size_t len, void *ctx);

/**
 * @brief Verifie la presence de la partition SPIFFS et monte le systeme de fichiers.
 */
bool history_storage_init(void);

/**
 * @brief Indique si le stockage d'historique est disponible.
 */
bool history_storage_is_available(void);

/**
 * @brief Ajoute une ligne JSONL d'incident dans /spiffs/historique.jsonl.
 */
esp_err_t history_storage_append(
    const char *session,
    uint32_t incident_num,
    const char *event_type,
    const char *level,
    const char *cause,
    float angle_deg,
    uint32_t uptime_ms
);

/**
 * @brief Diffuse le contenu de l'historique sous forme de tableau JSON valide "[...]".
 */
esp_err_t history_storage_stream_json(history_chunk_cb_t send_chunk, void *ctx);

/**
 * @brief Supprime le fichier d'historique.
 */
esp_err_t history_storage_reset(void);

#endif /* HISTORY_STORAGE_H */
