#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "http_server.h"
#include "uart_read.h"
#include "wifi_config.h"
#include "fall_detection.h"
#include "history_storage.h"
#include "cardio_monitor.h"
#include "comfort_lights.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HTTP_TAG "HTTP"
#define MAX_COORDINATES 100

/* Page HTML embarquee depuis main/web/index.html (via EMBED_TXTFILES) */
extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[]   asm("_binary_index_html_end");

static float latitude[MAX_COORDINATES];
static float longitude[MAX_COORDINATES];
static float speed[MAX_COORDINATES];
static int coord_count = 0;
static SemaphoreHandle_t s_gps_mutex = NULL;

/* Identifiant unique reinitialise a chaque demarrage */
static int session_id = 0;

void update_gps_data(float new_lat, float new_lon, float new_speed) {
    if (s_gps_mutex == NULL) {
        s_gps_mutex = xSemaphoreCreateMutex();
    }
    if (s_gps_mutex != NULL) {
        xSemaphoreTake(s_gps_mutex, portMAX_DELAY);
    }

    if (coord_count >= MAX_COORDINATES) {
        for (int i = 1; i < MAX_COORDINATES; i++) {
            latitude[i - 1] = latitude[i];
            longitude[i - 1] = longitude[i];
            speed[i - 1] = speed[i];
        }
        coord_count--;
    }
    latitude[coord_count] = new_lat;
    longitude[coord_count] = new_lon;
    speed[coord_count] = new_speed;
    coord_count++;

    if (s_gps_mutex != NULL) {
        xSemaphoreGive(s_gps_mutex);
    }
}

static void set_cors_headers(httpd_req_t *req) {
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
}

esp_err_t cors_options_handler(httpd_req_t *req) {
    set_cors_headers(req);
    httpd_resp_send(req, "", 0);
    return ESP_OK;
}

/* GET /: Interface web de surveillance et detection de chute */
static esp_err_t index_html_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, (const char *)index_html_start, HTTPD_RESP_USE_STRLEN);
}

/* GET /api/data: Donnees capteurs IMU et etat de detection de chute */
static esp_err_t fall_data_handler(httpd_req_t *req) {
    fall_telemetry_t snap;
    fall_detection_get_snapshot(&snap);

    char json[256];
    int len = snprintf(
        json,
        sizeof(json),
        "{"
        "\"angle_deg\":%.2f,"
        "\"angle_lateral_deg\":%.2f,"
        "\"acceleration_g\":%.2f,"
        "\"rotation_dps\":%.2f,"
        "\"alerte_active\":%s,"
        "\"etat\":\"%s\""
        "}",
        snap.angle_deg,
        snap.angle_lateral_deg,
        snap.acceleration_g,
        snap.rotation_dps,
        snap.alerte_active ? "true" : "false",
        snap.etat
    );

    if (len < 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    set_cors_headers(req);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, len);
}

static esp_err_t send_history_chunk_cb(const char *data, size_t len, void *ctx) {
    httpd_req_t *req = (httpd_req_t *)ctx;
    return httpd_resp_send_chunk(req, data, (ssize_t)len);
}

/* GET /api/historique: Historique JSON des chutes et fausses alertes */
static esp_err_t history_get_handler(httpd_req_t *req) {
    set_cors_headers(req);
    httpd_resp_set_type(req, "application/json");

    if (!history_storage_is_available()) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        const char *err_json = "{\"erreur\":\"Historique indisponible\"}";
        return httpd_resp_send(req, err_json, HTTPD_RESP_USE_STRLEN);
    }

    esp_err_t err = history_storage_stream_json(send_history_chunk_cb, req);
    if (err != ESP_OK) {
        ESP_LOGE(HTTP_TAG, "Erreur lors de l'envoi de l'historique.");
        return err;
    }

    /* Termine la reponse HTTP chunked */
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* GET /api/cardio: Donnees pouls, temperature, seuils et alertes cardio */
static esp_err_t cardio_data_handler(httpd_req_t *req) {
    cardio_snapshot_t snap;
    cardio_monitor_get_snapshot(&snap);

    char json[320];
    int len = snprintf(
        json,
        sizeof(json),
        "{"
        "\"bpm\":%d,"
        "\"doigt\":%s,"
        "\"pouls_pret\":%s,"
        "\"temp_prete\":%s,"
        "\"temp\":%.1f,"
        "\"pmin\":%d,"
        "\"pmax\":%d,"
        "\"tmin\":%.1f,"
        "\"tmax\":%.1f,"
        "\"alerte_confirmee\":%s,"
        "\"verif_alerte\":%s"
        "}",
        snap.bpm,
        snap.doigt ? "true" : "false",
        snap.pouls_pret ? "true" : "false",
        snap.temp_prete ? "true" : "false",
        snap.temp,
        snap.pmin,
        snap.pmax,
        snap.tmin,
        snap.tmax,
        snap.alerte_confirmee ? "true" : "false",
        snap.verif_alerte ? "true" : "false"
    );

    if (len < 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    set_cors_headers(req);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, len);
}

static bool extract_json_float(const char *body, const char *key, float *out_val) {
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char *p = strstr(body, pattern);
    if (p == NULL) {
        return false;
    }
    p = strchr(p + strlen(pattern), ':');
    if (p == NULL) {
        return false;
    }
    p++;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    char *endptr = NULL;
    float v = strtof(p, &endptr);
    if (endptr == p) {
        return false;
    }
    *out_val = v;
    return true;
}

/* GET ou POST /api/seuils: Met a jour les seuils cardio/temperature en RAM */
static esp_err_t cardio_seuils_handler(httpd_req_t *req) {
    bool has_pmin = false, has_pmax = false, has_tmin = false, has_tmax = false;
    int pmin = 0, pmax = 0;
    float tmin = 0.0f, tmax = 0.0f;

    char query[128] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[24];
        if (httpd_query_key_value(query, "pmin", val, sizeof(val)) == ESP_OK) {
            pmin = atoi(val);
            has_pmin = true;
        }
        if (httpd_query_key_value(query, "pmax", val, sizeof(val)) == ESP_OK) {
            pmax = atoi(val);
            has_pmax = true;
        }
        if (httpd_query_key_value(query, "tmin", val, sizeof(val)) == ESP_OK) {
            tmin = strtof(val, NULL);
            has_tmin = true;
        }
        if (httpd_query_key_value(query, "tmax", val, sizeof(val)) == ESP_OK) {
            tmax = strtof(val, NULL);
            has_tmax = true;
        }
    }

    if (req->method == HTTP_POST && req->content_len > 0 && req->content_len < 256) {
        char body[256];
        int received = httpd_req_recv(req, body, req->content_len);
        if (received > 0) {
            body[received] = '\0';
            float tmp = 0.0f;
            if (!has_pmin && extract_json_float(body, "pmin", &tmp)) {
                pmin = (int)tmp;
                has_pmin = true;
            }
            if (!has_pmax && extract_json_float(body, "pmax", &tmp)) {
                pmax = (int)tmp;
                has_pmax = true;
            }
            if (!has_tmin && extract_json_float(body, "tmin", &tmp)) {
                tmin = tmp;
                has_tmin = true;
            }
            if (!has_tmax && extract_json_float(body, "tmax", &tmp)) {
                tmax = tmp;
                has_tmax = true;
            }
        }
    }

    cardio_monitor_set_thresholds(has_pmin, pmin, has_pmax, pmax, has_tmin, tmin, has_tmax, tmax);

    cardio_snapshot_t snap;
    cardio_monitor_get_snapshot(&snap);

    char resp[160];
    int len = snprintf(
        resp,
        sizeof(resp),
        "{\"succes\":true,\"pmin\":%d,\"pmax\":%d,\"tmin\":%.1f,\"tmax\":%.1f}",
        snap.pmin, snap.pmax, snap.tmin, snap.tmax
    );

    set_cors_headers(req);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, resp, len);
}

/* GET /api/confort: Donnees SCD30 (climat/CO2) et etat eclairage (Grove LDR + LEDs) */
static esp_err_t confort_data_handler(httpd_req_t *req) {
    comfort_snapshot_t snap;
    comfort_lights_get_snapshot(&snap);

    char json[448];
    int len = snprintf(
        json,
        sizeof(json),
        "{"
        "\"scd30_ok\":%s,"
        "\"mesure_ok\":%s,"
        "\"temperature\":%.1f,"
        "\"humidite\":%.1f,"
        "\"co2\":%.0f,"
        "\"alerte_thermique\":\"%s\","
        "\"luminosite\":%d,"
        "\"seuil_sombre\":%d,"
        "\"seuil_clair\":%d,"
        "\"il_fait_sombre\":%s,"
        "\"obscurite_confirmee\":%s,"
        "\"tempo_ms\":%lu,"
        "\"forcer_phares\":%s,"
        "\"eclairage_actif\":%s,"
        "\"feu_arriere_on\":%s"
        "}",
        snap.scd30_ok ? "true" : "false",
        snap.mesure_ok ? "true" : "false",
        snap.temperature,
        snap.humidite,
        snap.co2,
        snap.alerte_thermique,
        snap.luminosite,
        snap.seuil_sombre,
        snap.seuil_clair,
        snap.il_fait_sombre ? "true" : "false",
        snap.obscurite_confirmee ? "true" : "false",
        (unsigned long)snap.tempo_ms,
        snap.forcer_phares ? "true" : "false",
        snap.eclairage_actif ? "true" : "false",
        snap.feu_arriere_on ? "true" : "false"
    );

    if (len < 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    set_cors_headers(req);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, len);
}

/* POST /api/phares/toggle: Bascule le forcage manuel des phares */
static esp_err_t phares_toggle_handler(httpd_req_t *req) {
    comfort_lights_toggle_override();

    comfort_snapshot_t snap;
    comfort_lights_get_snapshot(&snap);

    char resp[128];
    int len = snprintf(
        resp,
        sizeof(resp),
        "{\"succes\":true,\"forcer_phares\":%s,\"eclairage_actif\":%s}",
        snap.forcer_phares ? "true" : "false",
        (snap.obscurite_confirmee || snap.forcer_phares) ? "true" : "false"
    );

    set_cors_headers(req);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, resp, len);
}

/* POST /api/historique/reset: Reinitialise l'historique (NVS) */
static esp_err_t history_reset_handler(httpd_req_t *req) {
    set_cors_headers(req);
    httpd_resp_set_type(req, "application/json");

    if (!history_storage_is_available()) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        const char *err_json = "{\"erreur\":\"Historique indisponible\"}";
        return httpd_resp_send(req, err_json, HTTPD_RESP_USE_STRLEN);
    }

    if (history_storage_reset() != ESP_OK) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        const char *err_json = "{\"erreur\":\"Suppression impossible\"}";
        return httpd_resp_send(req, err_json, HTTPD_RESP_USE_STRLEN);
    }

    ESP_LOGI(HTTP_TAG, "Historique reinitialise depuis le site.");
    const char *ok_json = "{\"succes\":true,\"message\":\"Historique reinitialise\"}";
    return httpd_resp_send(req, ok_json, HTTPD_RESP_USE_STRLEN);
}

/* GET /gps: Renvoie le session_id et le tableau des coordonnees au format JSON */
esp_err_t gps_data_handler(httpd_req_t *req) {
    if (session_id == 0) {
        session_id = (rand() % 900000) + 100000;
    }

    if (s_gps_mutex != NULL) {
        xSemaphoreTake(s_gps_mutex, portMAX_DELAY);
    }

    int count = coord_count;
    int buffer_size = (count > 0) ? (80 * count + 64) : 128;
    char *json_response = (char *)malloc(buffer_size);
    if (json_response == NULL) {
        if (s_gps_mutex != NULL) {
            xSemaphoreGive(s_gps_mutex);
        }
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    char temp[80];
    snprintf(json_response, buffer_size, "{\"session_id\": %d, \"data\": [", session_id);

    for (int i = 0; i < count; i++) {
        snprintf(temp, sizeof(temp), "{\"latitude\": %.6f, \"longitude\": %.6f, \"speed\": %.2f}",
                 latitude[i], longitude[i], speed[i]);
        strcat(json_response, temp);
        if (i < count - 1) {
            strcat(json_response, ",");
        }
    }
    strcat(json_response, "]}");

    if (s_gps_mutex != NULL) {
        xSemaphoreGive(s_gps_mutex);
    }

    set_cors_headers(req);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json_response, strlen(json_response));
    free(json_response);
    return ESP_OK;
}

/* POST /gps: Ajoute manuellement une coordonnee GPS */
esp_err_t gps_post_handler(httpd_req_t *req) {
    char buf[128];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        return ESP_FAIL;
    }
    buf[ret] = '\0';
    float new_lat, new_lon;
    if (sscanf(buf, "{\"latitude\": %f, \"longitude\": %f}", &new_lat, &new_lon) == 2) {
        update_gps_data(new_lat, new_lon, 0.0f);
        set_cors_headers(req);
        httpd_resp_send(req, "OK", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    httpd_resp_send_500(req);
    return ESP_FAIL;
}

void wifi_init_sta(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_LOGI(HTTP_TAG, "Initializing Wi-Fi...");
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *sta_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASSWORD,
        },
    };

    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(HTTP_TAG, "Connecting to Wi-Fi (%s)...", WIFI_SSID);
    while (esp_wifi_connect() != ESP_OK) {
        ESP_LOGE(HTTP_TAG, "Failed to connect, retrying...");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }

    /* Attente de l'attribution de l'IP via DHCP et affichage dans les logs */
    esp_netif_ip_info_t ip_info = {0};
    int retry_count = 0;
    while (retry_count < 20) {
        if (esp_netif_get_ip_info(sta_netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
            break;
        }
        ESP_LOGW(HTTP_TAG, "Waiting for IP address... (%d/20)", retry_count + 1);
        vTaskDelay(pdMS_TO_TICKS(1000));
        retry_count++;
    }

    if (ip_info.ip.addr == 0) {
        ESP_LOGE(HTTP_TAG, "Failed to get IP address!");
    } else {
        ESP_LOGI(HTTP_TAG, "========================================");
        ESP_LOGI(HTTP_TAG, "  ESP32 IP Address : " IPSTR, IP2STR(&ip_info.ip));
        ESP_LOGI(HTTP_TAG, "========================================");
    }
}

void check_wifi_connection(void *pvParameters) {
    (void)pvParameters;
    while (1) {
        wifi_ap_record_t ap_info;
        if (esp_wifi_sta_get_ap_info(&ap_info) != ESP_OK) {
            ESP_LOGW(HTTP_TAG, "WiFi disconnected! Reconnecting...");
            esp_wifi_connect();
        }
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

void start_wifi_monitor(void) {
    xTaskCreate(check_wifi_connection, "wifi_monitor", 3072, NULL, 5, NULL);
}

static bool http_server_started = false;

void start_http_server(void *pvParameters) {
    (void)pvParameters;

    if (http_server_started) {
        ESP_LOGW(HTTP_TAG, "Server already running, skipping...");
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(HTTP_TAG, "Starting HTTP server...");
    http_server_started = true;

    if (s_gps_mutex == NULL) {
        s_gps_mutex = xSemaphoreCreateMutex();
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_handlers = 16;
    config.stack_size = 8192;
    config.uri_match_fn = httpd_uri_match_wildcard;

    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK) {
        /* Interface web principale (detection de chute) */
        const httpd_uri_t index_uri = {
            .uri = "/", .method = HTTP_GET, .handler = index_html_handler, .user_ctx = NULL
        };
        /* API detection de chute */
        const httpd_uri_t api_data_uri = {
            .uri = "/api/data", .method = HTTP_GET, .handler = fall_data_handler, .user_ctx = NULL
        };
        const httpd_uri_t api_history_uri = {
            .uri = "/api/historique", .method = HTTP_GET, .handler = history_get_handler, .user_ctx = NULL
        };
        const httpd_uri_t api_history_reset_uri = {
            .uri = "/api/historique/reset", .method = HTTP_POST, .handler = history_reset_handler, .user_ctx = NULL
        };
        /* API constantes vitales (cardio & temperature) */
        const httpd_uri_t api_cardio_uri = {
            .uri = "/api/cardio", .method = HTTP_GET, .handler = cardio_data_handler, .user_ctx = NULL
        };
        const httpd_uri_t api_seuils_get_uri = {
            .uri = "/api/seuils", .method = HTTP_GET, .handler = cardio_seuils_handler, .user_ctx = NULL
        };
        const httpd_uri_t api_seuils_post_uri = {
            .uri = "/api/seuils", .method = HTTP_POST, .handler = cardio_seuils_handler, .user_ctx = NULL
        };
        /* API confort (SCD30) & eclairage */
        const httpd_uri_t api_confort_uri = {
            .uri = "/api/confort", .method = HTTP_GET, .handler = confort_data_handler, .user_ctx = NULL
        };
        const httpd_uri_t api_phares_toggle_uri = {
            .uri = "/api/phares/toggle", .method = HTTP_POST, .handler = phares_toggle_handler, .user_ctx = NULL
        };
        /* API GPS existante */
        const httpd_uri_t gps_data_uri = {
            .uri = "/gps", .method = HTTP_GET, .handler = gps_data_handler, .user_ctx = NULL
        };
        const httpd_uri_t gps_post_uri = {
            .uri = "/gps", .method = HTTP_POST, .handler = gps_post_handler, .user_ctx = NULL
        };
        /* CORS preflight pour toutes les routes */
        const httpd_uri_t options_uri = {
            .uri = "/*", .method = HTTP_OPTIONS, .handler = cors_options_handler, .user_ctx = NULL
        };

        httpd_register_uri_handler(server, &index_uri);
        httpd_register_uri_handler(server, &api_data_uri);
        httpd_register_uri_handler(server, &api_history_uri);
        httpd_register_uri_handler(server, &api_history_reset_uri);
        httpd_register_uri_handler(server, &api_cardio_uri);
        httpd_register_uri_handler(server, &api_seuils_get_uri);
        httpd_register_uri_handler(server, &api_seuils_post_uri);
        httpd_register_uri_handler(server, &api_confort_uri);
        httpd_register_uri_handler(server, &api_phares_toggle_uri);
        httpd_register_uri_handler(server, &gps_data_uri);
        httpd_register_uri_handler(server, &gps_post_uri);
        httpd_register_uri_handler(server, &options_uri);

        ESP_LOGI(HTTP_TAG, "Serveur web demarre (/, /api/data, /api/historique, /api/historique/reset, /api/cardio, /api/seuils, /api/confort, /api/phares/toggle, /gps).");
    } else {
        ESP_LOGE(HTTP_TAG, "Echec demarrage serveur HTTP.");
        http_server_started = false;
    }

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}