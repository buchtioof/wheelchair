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
 * @brief Initialise la NVS et recharge l'historique sauvegarde.
 */
bool history_storage_init(void);

/**
 * @brief Indique si le stockage d'historique est disponible.
 */
bool history_storage_is_available(void);

/**
 * @brief Ajoute un incident a l'historique (sauvegarde en NVS).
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
 * @brief Efface tout l'historique.
 */
esp_err_t history_storage_reset(void);

#endif /* HISTORY_STORAGE_H */
