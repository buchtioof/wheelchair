/*
 * Mini-projet Fauteuil connecté - Mission 2 (S2CIEL A)
 * Pouls anti-faux-déclenchement (seuil durci) + Température (+6.5) stabilisés
 */

#include <WiFi.h>
#include <WebServer.h>
#include <Wire.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Adafruit_MLX90614.h>
#include "rgb_lcd.h"

const char* WIFI_NOM = "Fauteuil_Mme_Durand";
const char* WIFI_MDP = "12345678";

WebServer server(80);

const int PIN_POULS   = 34;
const int PIN_ONEWIRE = 32;

rgb_lcd lcd;
OneWire oneWire(PIN_ONEWIRE);
DallasTemperature capteurDS18B20(&oneWire);
Adafruit_MLX90614 capteurMLX = Adafruit_MLX90614();
bool mlxPresent = false;

// --- 1. Variables Pouls (Sensibilité durcie contre le déclenchement à vide) ---
float dc = 2048.0;
float acLisse = 0;
bool picEnCours = false;
unsigned long dernierBattement = 0;

// Seuil de détection durci : 28.0 au lieu de 14.0 (ignore le bruit lumineux ambiant)
const float SEUIL_DETECTION_POULS = 28.0;

const int TAILLE_MOY_BPM = 6;
int historiqueBpm[TAILLE_MOY_BPM];
int indexBpm = 0;
int nbMesuresBpm = 0;
int bpmMoyenStable = 0;
bool doigtPouls = false;

// --- 2. Variables Température (+6.5) ---
const int TAILLE_MOY_TEMP = 5;
float historiqueTemp[TAILLE_MOY_TEMP];
int indexTemp = 0;
int nbMesuresTemp = 0;
float tempMoyenneStable = 0.0;
bool doigtTemp = false;

// --- Seuils ---
int seuilPoulsMin  = 50;
int seuilPoulsMax  = 120;
float seuilTempMin = 35.0;
float seuilTempMax = 38.0;

unsigned long dernierScanTemp = 0;
unsigned long dernierAffichage = 0;

void handleData() {
  server.sendHeader("Access-Control-Allow-Origin", "*");

  // Exige au moins 3 vrais battements réguliers pour confirmer le pouls
  bool poulsPret = (doigtPouls && nbMesuresBpm >= 3);
  bool tempPrete = (doigtTemp && nbMesuresTemp >= 3);
  bool poucePose = (poulsPret || tempPrete);

  int bpmEnvoye     = poulsPret ? bpmMoyenStable : 0;
  float tempEnvoyee = tempPrete ? tempMoyenneStable : 0.0;

  String json = "{";
  json += "\"bpm\":" + String(bpmEnvoye) + ",";
  json += "\"doigt\":" + String(poucePose ? "true" : "false") + ",";
  json += "\"temp\":" + String(tempEnvoyee, 1) + ",";
  json += "\"pmin\":" + String(seuilPoulsMin) + ",";
  json += "\"pmax\":" + String(seuilPoulsMax) + ",";
  json += "\"tmin\":" + String(seuilTempMin, 1) + ",";
  json += "\"tmax\":" + String(seuilTempMax, 1);
  json += "}";
  server.send(200, "application/json", json);
}

void handleSeuils() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  if (server.hasArg("pmin")) seuilPoulsMin = server.arg("pmin").toInt();
  if (server.hasArg("pmax")) seuilPoulsMax = server.arg("pmax").toInt();
  if (server.hasArg("tmin")) seuilTempMin = server.arg("tmin").toFloat();
  if (server.hasArg("tmax")) seuilTempMax = server.arg("tmax").toFloat();
  server.send(200, "text/plain", "OK");
}

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);

  Wire.begin(21, 22);
  lcd.begin(16, 2);

  mlxPresent = capteurMLX.begin();
  capteurDS18B20.begin();
  capteurDS18B20.setWaitForConversion(false);
  capteurDS18B20.requestTemperatures();

  WiFi.softAP(WIFI_NOM, WIFI_MDP);
  IPAddress ip = WiFi.softAPIP();

  lcd.setRGB(0, 100, 255);
  lcd.setCursor(0, 0);
  lcd.print("WiFi: Fauteuil");
  lcd.setCursor(0, 1);
  lcd.print(ip);
  delay(2000);
  lcd.clear();

  server.on("/api/data", handleData);
  server.on("/api/seuils", handleSeuils);
  server.begin();
}

void loop() {
  server.handleClient();
  unsigned long maintenant = millis();

  // ===== 1. COLLECTE & MOYENNE DU POULS (Anti-déclenchement à vide) =====
  int brut = analogRead(PIN_POULS);
  dc = 0.95 * dc + 0.05 * brut;
  float ac = brut - dc;
  acLisse = 0.7 * acLisse + 0.3 * ac;

  // Ignore les valeurs saturées (capteur à l'air libre sous forte lumière)
  bool signalCoherent = (brut > 150 && brut < 3950);

  if (signalCoherent && acLisse > SEUIL_DETECTION_POULS && !picEnCours) {
    picEnCours = true;
    unsigned long intervalle = maintenant - dernierBattement;

    if (intervalle > 460 && intervalle < 1300) {
      int bpmInstant = (int)(60000.0 / intervalle);

      if (nbMesuresBpm == 0 || abs(bpmInstant - bpmMoyenStable) < 22) {
        historiqueBpm[indexBpm] = bpmInstant;
        indexBpm = (indexBpm + 1) % TAILLE_MOY_BPM;
        if (nbMesuresBpm < TAILLE_MOY_BPM) nbMesuresBpm++;

        long somme = 0;
        for (int i = 0; i < nbMesuresBpm; i++) {
          somme += historiqueBpm[i];
        }
        bpmMoyenStable = somme / nbMesuresBpm;
      }
      dernierBattement = maintenant;
    } else if (intervalle >= 1300) {
      // Si trop de temps s'est écoulé, c'est un bruit isolé : on réinitialise le compteur
      nbMesuresBpm = 0;
      indexBpm = 0;
      dernierBattement = maintenant;
    }
  }
  if (acLisse < -5.0) picEnCours = false;

  // Si plus de pulsation régulière depuis 3 secondes -> pouce retiré
  doigtPouls = (maintenant - dernierBattement) < 3000;
  if (!doigtPouls) {
    bpmMoyenStable = 0;
    nbMesuresBpm = 0;
    indexBpm = 0;
  }

  // ===== 2. COLLECTE & MOYENNE DE LA TEMPÉRATURE (+6.5) =====
  if (maintenant - dernierScanTemp >= 500) {
    dernierScanTemp = maintenant;
    float t = -127.0;

    if (mlxPresent) {
      float tMlx = capteurMLX.readObjectTempC();
      if (!isnan(tMlx) && tMlx > 0.0 && tMlx < 85.0) t = tMlx;
    }
    if (t < 0.0) {
      float tDs = capteurDS18B20.getTempCByIndex(0);
      if (tDs > -50.0 && tDs < 85.0) t = tDs;
      capteurDS18B20.requestTemperatures();
    }

    if (t > 0.0) {
      if (t >= 28.0) {
        doigtTemp = true;
        float tCalibree = t + 6.5;

        if (tCalibree >= 34.5 && tCalibree <= 39.2) {
          if (nbMesuresTemp > 0 && abs(tCalibree - tempMoyenneStable) > 1.5) {
            tCalibree = 0.75 * tempMoyenneStable + 0.25 * tCalibree;
          }

          historiqueTemp[indexTemp] = tCalibree;
          indexTemp = (indexTemp + 1) % TAILLE_MOY_TEMP;
          if (nbMesuresTemp < TAILLE_MOY_TEMP) nbMesuresTemp++;

          float sommeT = 0.0;
          for (int i = 0; i < nbMesuresTemp; i++) {
            sommeT += historiqueTemp[i];
          }
          tempMoyenneStable = sommeT / nbMesuresTemp;
        }
      } else {
        doigtTemp = false;
        tempMoyenneStable = 0.0;
        nbMesuresTemp = 0;
        indexTemp = 0;
      }
    }
  }

  // ===== 3. AFFICHAGE STABILISÉ TOUTES LES 2 SECONDES =====
  if (maintenant - dernierAffichage >= 2000) {
    dernierAffichage = maintenant;

    bool poulsPret = (doigtPouls && nbMesuresBpm >= 3);
    bool tempPrete = (doigtTemp && nbMesuresTemp >= 3);

    lcd.setCursor(0, 0);
    if (!poulsPret) {
      lcd.print("Pouls: -- bpm   ");
    } else {
      char bufferPouls[17];
      snprintf(bufferPouls, sizeof(bufferPouls), "Pouls: %3d bpm  ", bpmMoyenStable);
      lcd.print(bufferPouls);
    }

    lcd.setCursor(0, 1);
    if (!tempPrete) {
      lcd.print("Temp : -- C     ");
    } else {
      char bufferTemp[17];
      snprintf(bufferTemp, sizeof(bufferTemp), "Temp : %.1f C   ", tempMoyenneStable);
      lcd.print(bufferTemp);
    }

    bool alerteTemp  = (tempPrete && (tempMoyenneStable >= seuilTempMax || tempMoyenneStable < seuilTempMin));
    bool alertePouls = (poulsPret && (bpmMoyenStable < seuilPoulsMin || bpmMoyenStable > seuilPoulsMax));

    if (alerteTemp || alertePouls) {
      lcd.setRGB(255, 0, 0);   // ROUGE : Alerte
    } else if (poulsPret || tempPrete) {
      lcd.setRGB(0, 220, 40);  // VERT : Normal
    } else {
      lcd.setRGB(0, 80, 200);  // BLEU : Attente
    }
  }

  delay(10);
}