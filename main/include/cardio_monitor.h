#ifndef CARDIO_MONITOR_H
#define CARDIO_MONITOR_H

#include <stdbool.h>
#include "esp_err.h"

typedef struct {
    int bpm;
    bool doigt;
    bool pouls_pret;
    bool temp_prete;
    bool doigt_pouls;
    bool doigt_temp;
    float temp;
    int pmin;
    int pmax;
    float tmin;
    float tmax;
    bool alerte_confirmee;
    bool verif_alerte;
} cardio_snapshot_t;

/**
 * @brief Initialise l'ADC (KY-039) et les capteurs de temperature (MLX90614 / DS18B20).
 */
esp_err_t cardio_monitor_init(void);

/**
 * @brief Tache FreeRTOS de traitement du pouls, de la temperature et des alertes.
 */
void cardio_monitor_task(void *pvParameters);

/**
 * @brief Retourne une copie thread-safe de l'etat cardio/temperature courant.
 */
void cardio_monitor_get_snapshot(cardio_snapshot_t *out);

/**
 * @brief Met a jour les seuils medicaux en RAM.
 */
void cardio_monitor_set_thresholds(bool has_pmin, int pmin,
                                   bool has_pmax, int pmax,
                                   bool has_tmin, float tmin,
                                   bool has_tmax, float tmax);

#endif /* CARDIO_MONITOR_H */
