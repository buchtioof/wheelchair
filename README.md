# Fauteuil roulant connecté (GPS + Détection de chute + Constantes vitales + Confort & Éclairage)

Projet ESP32 sous **ESP-IDF** intégrant dans un firmware C unifié :

- **Suivi GPS (UART1 / NMEA)** basé sur [GPS_ESP32](https://github.com/johannajes/GPS_ESP32/tree/main).
- **Détection de chute complète (IMU I2C FXOS8700 + FXAS21002C)** portée depuis le [fall-detection de Ascafun](https://github.com/buchtioof/wheelchair/tree/fall-detection) :
  - Détection par **basculement prolongé** (> 45° avant/arrière ou latéral pendant > 2 s).
  - Détection par **choc suivi d'immobilité** (> 3 g puis immobilité ≥ 2 s dans une fenêtre de 5 s).
  - Classification automatique des **fausses alertes** (redressement ≤ 10 s confirmé 300 ms) vs **redressement tardif** (> 10 s), sans annulation automatique d'un choc survenu à l'horizontale.
  - **Réarmement manuel** en envoyant `r` sur le moniteur série.
  - **Signalisation locale** : LED rouge (GPIO 26) + buzzer 2000 Hz via PWM LEDC (GPIO 25).
  - **Historique persistant** des 50 derniers incidents en **NVS** (partition `nvs` de la table par défaut, conservé après redémarrage).
- **Surveillance des constantes vitales (Pouls & Température)** portée depuis le [bpm-detector de Mascarade](https://github.com/buchtioof/wheelchair/tree/bpm-detector) :
  - **Pouls (KY-039 sur ADC1 GPIO 34)** : échantillonnage 20 ms anti-scintillement 50/100 Hz et validation de régularité cardiaque.
  - **Température (MLX90614 I2C `0x5A` + secours DS18B20 1-Wire sur GPIO 32)** : détection présence peau, conversion peau → corps et filtre médian.
  - **Confirmation d'alerte sur 5 s** (anti-fausse alerte) avec seuils configurables en RAM (`/api/seuils`).
- **Confort thermique, qualité d'air & éclairage automatique/manuel** portée depuis le [lights-air-quality de Mascarade](https://github.com/buchtioof/wheelchair/tree/lights-air-quality) :
  - **Confort & qualité d'air (Sensirion SCD30 sur I2C `0x61`)** : mesure température, humidité et CO₂, alertes thermiques (`< 16 °C` froid / `> 30 °C` chaleur) et diagnostic série toutes les 10 s (`m` pour mesure immédiate).
  - **Éclairage automatique & manuel (Grove Light Sensor sur ADC1 GPIO 39)** : hystérésis (`< 350` allumage / `> 500` extinction) avec temporisation de confirmation 2 s, forçage manuel (`f` en série ou bouton web), phares avant blancs fixes (GPIO 19) et feu arrière rouge clignotant 500 ms (GPIO 23).
- **Interface web unifiée embarquée** (`main/web/index.html`) regroupant sur un même tableau de bord la **carte Leaflet GPS + Geofencing**, la **jauge & visualisation dynamique d'inclinaison**, les **mesures IMU**, les **constantes vitales + seuils**, le **confort SCD30 & l'éclairage** et l'**historique des chutes** (`/`, `/api/data`, `/api/historique`, `/api/historique/reset`, `/api/cardio`, `/api/seuils`, `/api/confort`, `/api/phares/toggle`, `/gps`).

## Brochage ESP32

| Fonction | Broche ESP32 | Détails |
|---|---|---|
| GPS RX (vers TX du module GPS) | GPIO 4 | UART1, 9600 bauds |
| GPS TX (vers RX du module GPS) | GPIO 5 | UART1, 9600 bauds |
| LED Fix GPS | GPIO 18 | Allumée lorsqu'un fix GPS valide est reçu |
| Phares avant (LED blanche) | GPIO 19 | Éclairage fixe (auto nuit ou forçage manuel) |
| I2C SDA (bus partagé) | GPIO 21 | FXOS8700 (`0x1F`), FXAS21002C (`0x21`), MLX90614 (`0x5A`), SCD30 (`0x61`) |
| I2C SCL (bus partagé) | GPIO 22 | Partagé entre IMU, MLX90614 (100 kHz) et SCD30 (50 kHz) |
| Feu arrière (LED rouge) | GPIO 23 | Clignote toutes les 500 ms lorsque les phares sont actifs |
| Buzzer alerte chute | GPIO 25 | Signal PWM 2000 Hz (LEDC) |
| LED rouge alerte chute | GPIO 26 | Fixe en alerte, clignote (200 ms) si capteur IMU absent |
| Capteur pouls KY-039 (S) | GPIO 34 | ADC1_CH6 (12 bits), alimentation 3,3 V |
| Capteur temp. DS18B20 (DATA) | GPIO 32 | Bus 1-Wire (secours), pull-up 4,7 kΩ vers 3,3 V |
| Grove Light Sensor (SIG) | GPIO 39 | ADC1_CH3 (12 bits), alimentation 3,3 V |

### Circuit éléctrique
!(Branchement actuel)[https://raw.githubusercontent.com/buchtioof/wheelchair/47d18e2553c8785b987e95cd776b7f743a3c6a86/assets/wiring_v2.svg]

## Routes HTTP (port 80)

| Méthode | Route | Description |
|---|---|---|
| `GET` | `/` | Interface web de surveillance unifiée (`main/web/index.html`) |
| `GET` | `/api/data` | Mesures IMU temps réel (`angle_deg`, `angle_lateral_deg`, `acceleration_g`, `rotation_dps`, `alerte_active`, `etat`) |
| `GET` | `/api/historique` | Tableau JSON des incidents enregistrés en NVS |
| `POST` | `/api/historique/reset` | Efface l'historique des incidents |
| `GET` | `/api/cardio` | Mesures pouls/température, seuils et état d'alerte (`bpm`, `doigt`, `temp`, `pmin`, `pmax`, `tmin`, `tmax`, `alerte_confirmee`, `verif_alerte`) |
| `GET` / `POST` | `/api/seuils` | Met à jour les seuils médicaux en RAM (`pmin`, `pmax`, `tmin`, `tmax`) |
| `GET` | `/api/confort` | Mesures SCD30 (`temperature`, `humidite`, `co2`, `alerte_thermique`) et état éclairage (`luminosite`, `tempo_ms`, `forcer_phares`, `eclairage_actif`, `feu_arriere_on`) |
| `POST` | `/api/phares/toggle` | Bascule le forçage manuel des phares |
| `GET` | `/gps` | Identifiant de session et historique des coordonnées GPS |
| `POST` | `/gps` | Injection manuelle d'une coordonnée `{"latitude": ..., "longitude": ...}` |
| `OPTIONS` | `/*` | Pré-requêtes CORS |

## Configuration

1. **Wi-Fi** : copier `main/include/wifi_credentials.h.example` vers `main/include/wifi_credentials.h` et renseigner `SECRET_WIFI_SSID` et `SECRET_WIFI_PASSWORD`.
2. **Détection de chute** : adapter si besoin les seuils ou broches dans `main/include/fall_config.h`.
3. **Cardio & température** : adapter si besoin les broches, constantes de calibration ou seuils par défaut dans `main/include/cardio_config.h`.
4. **Confort & éclairage** : adapter si besoin les broches, seuils thermiques ou seuils de luminosité dans `main/include/comfort_config.h`.

## Compilation et flash (ESP-IDF)

```bash
idf.py set-target esp32
idf.py build
idf.py flash monitor
```