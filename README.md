# wheelchair (ESP-IDF — GPS + Détection de chute)

Projet ESP32 sous **ESP-IDF** intégrant dans un firmware C unifié :

- **Suivi GPS (UART1 / NMEA)** basé sur [GPS_ESP32](https://github.com/johannajes/GPS_ESP32/tree/main) et compatible avec le site ReactJS [wheelchair_web](https://github.com/buchtioof/wheelchair_web) (`/gps`).
- **Détection de chute complète (IMU I2C FXOS8700 + FXAS21002C)** portée depuis `Fauteuil_Roulant.ino` :
  - Détection par **basculement prolongé** (> 45° avant/arrière ou latéral pendant > 2 s).
  - Détection par **choc suivi d'immobilité** (> 3 g puis immobilité ≥ 2 s dans une fenêtre de 5 s).
  - Classification automatique des **fausses alertes** (redressement ≤ 10 s confirmé 300 ms) vs **redressement tardif** (> 10 s), sans annulation automatique d'un choc survenu à l'horizontale.
  - **Réarmement manuel** en envoyant `r` sur le moniteur série.
  - **Signalisation locale** : LED rouge (GPIO 26) + buzzer 2000 Hz via PWM LEDC (GPIO 25).
  - **Historique persistant** des incidents en JSONL dans une partition **SPIFFS** (`/spiffs/historique.jsonl`).
  - **Interface web unifiée embarquée** (`main/web/index.html`) regroupant sur un même tableau de bord la **carte Leaflet GPS + Geofencing** (issue de `wheelchair_web`), la **jauge & visualisation dynamique d'inclinaison**, les **mesures IMU** et l'**historique des chutes** (`/`, `/api/data`, `/api/historique`, `/api/historique/reset`, `/gps`).
  - **Client MQTT natif (`esp_mqtt_client`)** optionnel avec file d'alertes prioritaire, télémétrie périodique et Last Will (`hors_ligne` / `en_ligne`).

## Brochage ESP32

| Fonction | Broche ESP32 | Détails |
|---|---|---|
| GPS RX (vers TX du module GPS) | GPIO 4 | UART1, 9600 bauds |
| GPS TX (vers RX du module GPS) | GPIO 5 | UART1, 9600 bauds |
| LED Fix GPS | GPIO 18 | Allumée lorsqu'un fix GPS valide est reçu |
| I2C SDA (FXOS8700 + FXAS21002C) | GPIO 21 | 100 kHz, adresses `0x1F` et `0x21` |
| I2C SCL (FXOS8700 + FXAS21002C) | GPIO 22 | 100 kHz |
| Buzzer alerte chute | GPIO 25 | Signal PWM 2000 Hz (LEDC) |
| LED rouge alerte chute | GPIO 26 | Fixe en alerte, clignote (200 ms) si capteur IMU absent |

## Routes HTTP (port 80)

| Méthode | Route | Description |
|---|---|---|
| `GET` | `/` | Interface web de surveillance et détection de chute (`main/web/index.html`) |
| `GET` | `/api/data` | Mesures IMU temps réel (`angle_deg`, `angle_lateral_deg`, `acceleration_g`, `rotation_dps`, `alerte_active`, `etat`) |
| `GET` | `/api/historique` | Tableau JSON des incidents enregistrés sur SPIFFS |
| `POST` | `/api/historique/reset` | Efface le fichier `/spiffs/historique.jsonl` |
| `GET` | `/gps` | Identifiant de session et historique des coordonnées GPS |
| `POST` | `/gps` | Injection manuelle d'une coordonnée `{"latitude": ..., "longitude": ...}` |
| `OPTIONS` | `/*` | Pré-requêtes CORS |

## Configuration

1. **Wi-Fi** : copier `main/include/wifi_credentials.h.exemple` vers `main/include/wifi_credentials.h` et renseigner `SECRET_WIFI_SSID` et `SECRET_WIFI_PASSWORD`.
2. **Détection de chute & MQTT** : adapter si besoin les seuils, broches ou paramètres MQTT (`MQTT_ACTIF`, `MQTT_SERVEUR`, identifiants, topics) dans `main/include/fall_config.h`.
3. **Partition SPIFFS** : `partitions.csv` et `sdkconfig.defaults` définissent automatiquement une partition `spiffs` de 1 Mo (pour ESP32 Flash 4 Mo).

## Compilation et flash (ESP-IDF)

```bash
idf.py set-target esp32
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```