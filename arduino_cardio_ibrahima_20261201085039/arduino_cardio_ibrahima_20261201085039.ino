/*
 * Mini-projet Fauteuil connecté - Mission 2 (S2CIEL A)
 * Haute fiabilité :
 *  - Anti-scintillement 50/100 Hz sur KY-039 (intégration 20 ms)
 *  - Validation par régularité cardiaque (rejette le bruit et le vide)
 *  - Confirmation d'alerte sur 5 secondes (anti-fausse alerte infirmière)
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

// =========================================================================
// RÉGLAGES DE PRÉCISION
// =========================================================================
const float SEUIL_POULS_MIN       = 8.0;   // Seuil après suppression du bruit 50/100Hz
const float SEUIL_PRESENCE_TEMP   = 25.5;  // Détection de présence peau
const float TEMP_PEAU_REF         = 30.2;  // Mets ici la valeur MLX_Obj lue au Moniteur Série sur peau normale
const float COEFF_CORP            = 0.65;  // Conversion peau -> corps (1.0 si mesure au front/poignet)
const unsigned long DELAI_LCD     = 1000;  // Rafraîchissement : 1 seconde
const unsigned long CONFIRM_MS    = 5000;  // 5 s d'anomalie continue avant d'alerter l'infirmière
// =========================================================================

WebServer server(80);

const int PIN_POULS   = 34;
const int PIN_ONEWIRE = 32;

rgb_lcd lcd;
OneWire oneWire(PIN_ONEWIRE);
DallasTemperature capteurDS18B20(&oneWire);
Adafruit_MLX90614 capteurMLX = Adafruit_MLX90614();
bool mlxPresent = false;

// --- 1. Variables Pouls (Anti-50/100 Hz + Contrôle de régularité) ---
float binPrecedent = 2048.0;
float dc = 2048.0;
float acLisse = 0.0;
float enveloppe = 8.0;
bool picEnCours = false;
unsigned long dernierBattement = 0;

const int TAILLE_MOY_BPM = 4;
int historiqueBpm[TAILLE_MOY_BPM];
int indexBpm = 0;
int nbMesuresBpm = 0;
int bpmStable = 0;
int ecartBpm = 0;
bool doigtPouls = false;
bool poulsFiable = false;

// --- 2. Variables Température ---
const int TAILLE_MOY_TEMP = 4;
float historiqueTemp[TAILLE_MOY_TEMP];
int indexTemp = 0;
int nbMesuresTemp = 0;
int echantillonsChauffe = 0;
float tempBrute = 0.0;
float tempAmbiante = 21.0;
float tempStable = 0.0;
bool doigtTemp = false;
float seuilTempDynamique = SEUIL_PRESENCE_TEMP;

// --- 3. Seuils médicaux & Confirmation anti-fausse alerte ---
int seuilPoulsMin  = 50;
int seuilPoulsMax  = 120;
float seuilTempMin = 35.0;
float seuilTempMax = 38.0;

unsigned long debutAlerte = 0;
bool alerteInstantanee = false;
bool alerteConfirmee = false;

unsigned long dernierScanTemp = 0;
unsigned long dernierAffichage = 0;
bool forcerAffichage = false;

// --- Lecture KY-039 sur 10 ms exacts (20 mesures espacées de 500 µs) ---
// Combiné à la tranche précédente (= 20 ms), supprime le 50 Hz ET le 100 Hz des lampes !
float lireTranche10ms() {
  long somme = 0;
  const int N = 20;
  unsigned long t0 = micros();
  for (int i = 0; i < N; i++) {
    somme += analogRead(PIN_POULS);
    while ((micros() - t0) < (unsigned long)((i + 1) * 500)) {
      // cadence exacte à 2000 Hz
    }
  }
  return (float)somme / (float)N;
}

// --- Vérifie que le rythme cardiaque est RÉGULIER (rejette le bruit aléatoire) ---
bool calculerBpmFiable(const int* tab, int n, int &bpmOut, int &ecartOut) {
  if (n < 3) return false;
  int tmp[4];
  for (int i = 0; i < n; i++) tmp[i] = tab[i];
  for (int i = 0; i < n - 1; i++) {
    for (int j = i + 1; j < n; j++) {
      if (tmp[j] < tmp[i]) { int x = tmp[i]; tmp[i] = tmp[j]; tmp[j] = x; }
    }
  }
  if (n == 3) {
    ecartOut = tmp[2] - tmp[0];
    bpmOut   = tmp[1];
    return (ecartOut <= 18); // 3 battements cohérents
  }
  // n == 4 : au moins 3 des 4 battements doivent être cohérents (tolère 1 seul faux mouvement)
  ecartOut = tmp[2] - tmp[1];
  bpmOut   = (tmp[1] + tmp[2]) / 2;
  bool troisCoherents = ((tmp[2] - tmp[0]) <= 20) || ((tmp[3] - tmp[1]) <= 20);
  return (ecartOut <= 14) && troisCoherents;
}

float moyenneSansExtremesFloat(const float* tab, int n) {
  float tmp[4];
  for (int i = 0; i < n; i++) tmp[i] = tab[i];
  for (int i = 0; i < n - 1; i++) {
    for (int j = i + 1; j < n; j++) {
      if (tmp[j] < tmp[i]) { float x = tmp[i]; tmp[i] = tmp[j]; tmp[j] = x; }
    }
  }
  if (n == 1) return tmp[0];
  if (n == 2) return (tmp[0] + tmp[1]) / 2.0f;
  if (n == 3) return tmp[1];
  return (tmp[1] + tmp[2]) / 2.0f;
}

void handleData() {
  server.sendHeader("Access-Control-Allow-Origin", "*");

  bool poulsPret = (doigtPouls && poulsFiable);
  bool tempPrete = (doigtTemp && nbMesuresTemp >= 3);
  bool poucePose = (poulsPret || tempPrete);

  int bpmEnvoye     = poulsPret ? bpmStable : 0;
  float tempEnvoyee = tempPrete ? tempStable : 0.0;

  String json = "{";
  json += "\"bpm\":" + String(bpmEnvoye) + ",";
  json += "\"doigt\":" + String(poucePose ? "true" : "false") + ",";
  json += "\"temp\":" + String(tempEnvoyee, 1) + ",";
  json += "\"pmin\":" + String(seuilPoulsMin) + ",";
  json += "\"pmax\":" + String(seuilPoulsMax) + ",";
  json += "\"tmin\":" + String(seuilTempMin, 1) + ",";
  json += "\"tmax\":" + String(seuilTempMax, 1) + ",";
  json += "\"alerte_confirmee\":" + String(alerteConfirmee ? "true" : "false") + ",";
  json += "\"verif_alerte\":" + String((alerteInstantanee && !alerteConfirmee) ? "true" : "false");
  json += "}";
  server.send(200, "application/json", json);
}

void handleSeuils() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  if (server.hasArg("pmin")) seuilPoulsMin = server.arg("pmin").toInt();
  if (server.hasArg("pmax")) seuilPoulsMax = server.arg("pmax").toInt();
  if (server.hasArg("tmin")) seuilTempMin = server.arg("tmin").toFloat();
  if (server.hasArg("tmax")) seuilTempMax = server.arg("tmax").toFloat();
  forcerAffichage = true;
  server.send(200, "text/plain", "OK");
}

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);

  // Initialise la baseline du capteur de pouls pour éviter tout faux pic au démarrage
  binPrecedent = lireTranche10ms();
  dc = binPrecedent;

  Wire.begin(21, 22);
  lcd.begin(16, 2);

  mlxPresent = capteurMLX.begin();
  capteurDS18B20.begin();
  capteurDS18B20.setResolution(9);
  capteurDS18B20.setWaitForConversion(false);
  capteurDS18B20.requestTemperatures();

  if (mlxPresent) {
    float amb = capteurMLX.readAmbientTempC();
    if (!isnan(amb) && amb > 10.0 && amb < 30.0) {
      tempAmbiante = amb;
      seuilTempDynamique = constrain(amb + 3.0f, 24.5f, 27.0f);
    }
  }

  WiFi.softAP(WIFI_NOM, WIFI_MDP);
  IPAddress ip = WiFi.softAPIP();

  lcd.setRGB(0, 100, 255);
  lcd.setCursor(0, 0);
  lcd.print("WiFi: Fauteuil");
  lcd.setCursor(0, 1);
  lcd.print(ip);
  delay(1500);
  lcd.clear();

  server.on("/api/data", handleData);
  server.on("/api/seuils", handleSeuils);
  server.begin();
}

void loop() {
  server.handleClient();
  unsigned long maintenant = millis();

  // ===== 1. POULS : FILTRE ANTI-NÉONS (20 ms) + CONTRÔLE DE RÉGULARITÉ =====
  float binActuel = lireTranche10ms();
  float brut = (binActuel + binPrecedent) * 0.5f;
  binPrecedent = binActuel;

  dc = 0.94f * dc + 0.06f * brut;
  float ac = brut - dc;
  acLisse = 0.65f * acLisse + 0.35f * ac;

  enveloppe = enveloppe * 0.992f;
  float amp = fabs(acLisse);
  if (amp > enveloppe) enveloppe = amp;
  if (enveloppe > 45.0f) enveloppe = 45.0f;

  float seuilPic = constrain(enveloppe * 0.45f, SEUIL_POULS_MIN, 20.0f);

  if (acLisse > seuilPic && !picEnCours) {
    picEnCours = true;
    unsigned long intervalle = maintenant - dernierBattement;

    if (intervalle > 428 && intervalle < 1360) {
      int bpmInstant = (int)(60000.0 / intervalle);
      historiqueBpm[indexBpm] = bpmInstant;
      indexBpm = (indexBpm + 1) % TAILLE_MOY_BPM;
      if (nbMesuresBpm < TAILLE_MOY_BPM) nbMesuresBpm++;

      int bpmCalc = 0, ecartCalc = 0;
      bool ancienFiable = poulsFiable;
      poulsFiable = calculerBpmFiable(historiqueBpm, nbMesuresBpm, bpmCalc, ecartCalc);
      ecartBpm = ecartCalc;
      if (poulsFiable) {
        bpmStable = bpmCalc;
        if (!ancienFiable) forcerAffichage = true;
      }
      dernierBattement = maintenant;
    } else if (intervalle >= 1360) {
      dernierBattement = maintenant;
    }
  }
  if (acLisse < seuilPic * 0.15f) {
    picEnCours = false;
  }

  bool ancienDoigtPouls = doigtPouls;
  doigtPouls = (dernierBattement > 0) && ((maintenant - dernierBattement) < 3500);
  if (!doigtPouls && ancienDoigtPouls) {
    poulsFiable = false;
    bpmStable = 0;
    nbMesuresBpm = 0;
    indexBpm = 0;
    ecartBpm = 0;
    forcerAffichage = true;
  }

  // ===== 2. TEMPÉRATURE : LECTURE RAPIDE (250 ms) + FILTRE MÉDIAN =====
  if (maintenant - dernierScanTemp >= 250) {
    dernierScanTemp = maintenant;
    float t = -127.0;

    if (mlxPresent) {
      float tMlx = capteurMLX.readObjectTempC();
      float tAmb = capteurMLX.readAmbientTempC();
      if (!isnan(tAmb) && tAmb > 5.0 && tAmb < 45.0) tempAmbiante = tAmb;
      if (!isnan(tMlx) && tMlx > 0.0 && tMlx < 85.0) t = tMlx;
    }
    if (t < 0.0) {
      float tDs = capteurDS18B20.getTempCByIndex(0);
      if (tDs > -50.0 && tDs < 85.0) t = tDs;
      capteurDS18B20.requestTemperatures();
    }

    if (t > 0.0) {
      tempBrute = t;
      if (t >= seuilTempDynamique) {
        if (!doigtTemp) {
          doigtTemp = true;
          echantillonsChauffe = 0;
          forcerAffichage = true;
        }
        if (echantillonsChauffe < 1) {
          echantillonsChauffe++;
        } else {
          float tFinale = 36.8f + (t - TEMP_PEAU_REF) * COEFF_CORP;
          if (tFinale >= 32.5f && tFinale <= 41.5f) {
            historiqueTemp[indexTemp] = tFinale;
            indexTemp = (indexTemp + 1) % TAILLE_MOY_TEMP;
            if (nbMesuresTemp < TAILLE_MOY_TEMP) {
              nbMesuresTemp++;
              if (nbMesuresTemp == 3) forcerAffichage = true;
            }
            tempStable = moyenneSansExtremesFloat(historiqueTemp, nbMesuresTemp);
          }
        }
      } else if (doigtTemp) {
        doigtTemp = false;
        tempStable = 0.0;
        nbMesuresTemp = 0;
        indexTemp = 0;
        echantillonsChauffe = 0;
        forcerAffichage = true;
      }
    }
  }

  // ===== 3. CONFIRMATION D'ALERTE SUR 5 SECONDES (ANTI-FAUSSE ALERTE) =====
  bool poulsPret = (doigtPouls && poulsFiable);
  bool tempPrete = (doigtTemp && nbMesuresTemp >= 3);
  bool alerteTemp  = (tempPrete && (tempStable >= seuilTempMax || tempStable < seuilTempMin));
  bool alertePouls = (poulsPret && (bpmStable < seuilPoulsMin || bpmStable > seuilPoulsMax));

  alerteInstantanee = (alerteTemp || alertePouls);
  if (alerteInstantanee) {
    if (debutAlerte == 0) {
      debutAlerte = maintenant;
      forcerAffichage = true;
    } else if (!alerteConfirmee && (maintenant - debutAlerte) >= CONFIRM_MS) {
      alerteConfirmee = true;
      forcerAffichage = true;
    }
  } else {
    if (debutAlerte != 0 || alerteConfirmee) forcerAffichage = true;
    debutAlerte = 0;
    alerteConfirmee = false;
  }

  // ===== 4. AFFICHAGE ÉCRAN LCD RGB + DIAGNOSTIC SÉRIE (1 seconde) =====
  if (forcerAffichage || (maintenant - dernierAffichage >= DELAI_LCD)) {
    dernierAffichage = maintenant;
    forcerAffichage = false;

    lcd.setCursor(0, 0);
    if (!doigtPouls || nbMesuresBpm == 0) {
      lcd.print("Pouls: -- bpm   ");
    } else if (!poulsFiable) {
      lcd.print("Pouls: Mesure...");
    } else {
      char bufferPouls[17];
      snprintf(bufferPouls, sizeof(bufferPouls), "Pouls: %3d bpm  ", bpmStable);
      lcd.print(bufferPouls);
    }

    lcd.setCursor(0, 1);
    if (!doigtTemp) {
      lcd.print("Temp : -- C     ");
    } else if (!tempPrete) {
      lcd.print("Temp : Mesure...");
    } else {
      char bufferTemp[17];
      snprintf(bufferTemp, sizeof(bufferTemp), "Temp : %.1f C   ", tempStable);
      lcd.print(bufferTemp);
    }

    if (alerteConfirmee) {
      lcd.setRGB(255, 0, 0);   // ROUGE : Alerte confirmée (5 s) -> infirmière prévenue
    } else if (alerteInstantanee) {
      lcd.setRGB(255, 140, 0); // ORANGE : Anomalie en cours de vérification (5 s)
    } else if (poulsPret || tempPrete) {
      lcd.setRGB(0, 220, 40);  // VERT : Mesure fiable et normale
    } else {
      lcd.setRGB(0, 80, 200);  // BLEU : En attente
    }

    // Diagnostic précis (ouvre le Moniteur Série à 115200 bauds)
    Serial.print("[DIAG] Pouls_AC="); Serial.print(acLisse, 1);
    Serial.print(" BPM="); Serial.print(bpmStable);
    Serial.print(" (Fiable="); Serial.print(poulsFiable);
    Serial.print(" Ecart="); Serial.print(ecartBpm);
    Serial.print(") | MLX_Obj="); Serial.print(tempBrute, 1);
    Serial.print("C MLX_Amb="); Serial.print(tempAmbiante, 1);
    Serial.print("C -> Affiche="); Serial.print(tempStable, 1);
    Serial.println("C");
  }

  yield();
}