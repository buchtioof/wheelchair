#ifndef COMFORT_LIGHTS_H
#define COMFORT_LIGHTS_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    bool scd30_ok;
    bool mesure_ok;
    float temperature;
    float humidite;
    float co2;
    const char *alerte_thermique; /* "normal", "froid", "chaleur" */
    int luminosite;
    int seuil_sombre;
    int seuil_clair;
    bool il_fait_sombre;
    bool obscurite_confirmee;
    uint32_t tempo_ms;
    bool forcer_phares;
    bool eclairage_actif;
    bool feu_arriere_on;
} comfort_snapshot_t;

/**
 * @brief Initialise les LEDs d'eclairage, le canal ADC du capteur de luminosite et le SCD30.
 */
esp_err_t comfort_lights_init(void);

/**
 * @brief Tache FreeRTOS gerant la lecture SCD30, l'automatisme eclairage (tempo 2 s) et les LEDs.
 */
void comfort_lights_task(void *pvParameters);

/**
 * @brief Retourne une copie thread-safe de l'etat confort & eclairage courant.
 */
void comfort_lights_get_snapshot(comfort_snapshot_t *out);

/**
 * @brief Bascule le forcage manuel des phares (retourne le nouvel etat du forcage).
 */
bool comfort_lights_toggle_override(void);

/**
 * @brief Declenche un affichage immediat du diagnostic climatique SCD30 dans la console serie.
 */
void comfort_lights_log_now(void);

#endif /* COMFORT_LIGHTS_H */
