#include <Wire.h>
#include <Adafruit_SCD30.h>

// --- Brochage (uPesy ESP32) ---
#define PIN_I2C_SDA     21      // SCD30 (broche SDA)
#define PIN_I2C_SCL     22      // SCD30 (broche SCL)
#define PIN_LED_PHARES  19      // LED blanche (phares avant)
#define PIN_LED_ARRIERE 18      // LED rouge (feu arrière clignotant)
#define PIN_LDR         34      // Grove Light Sensor (broche SIG -> GPIO34)

// --- Paramètres Mission 5 ---
const float SEUIL_CHALEUR_C = 30.0;
const float SEUIL_FROID_C   = 16.0;

// Hystérésis luminosité calibrée
int SEUIL_ALLUMAGE_SOMBRE  = 350;
int SEUIL_EXTINCTION_CLAIR = 500;

// Délai de confirmation avant allumage automatique (2000 ms = 2 secondes)
const unsigned long DELAI_ALLUMAGE_MS        = 2000;

// Délai du diagnostic climatique (10000 ms = 10 secondes)
const unsigned long INTERVALLE_MESURE_MS       = 10000;
const unsigned long INTERVALLE_CLIGNOTEMENT_MS = 500;   // 0,5 seconde
const unsigned long INTERVALLE_AFFICHAGE_LDR   = 1000;  // 1 seconde

// --- Objets & Variables d'état ---
Adafruit_SCD30 scd30;

bool  scd30Detecte       = false;
bool  premiereMesureOk   = false;
float derniereTemp       = 0.0;
float derniereHumidite   = 0.0;
float dernierCO2         = 0.0;

bool ilFaitSombre         = false;
bool obscuriteConfirmee   = false;
bool forcerPhares         = false;
bool eclairageActif       = false;
bool etatLedArriere       = false;

unsigned long debutDetectionSombre = 0;
unsigned long dernierClignotement  = 0;
unsigned long derniereMesure       = 0;
unsigned long dernierAffichageLDR  = 0;

void mettreAJourSCD30() {
  if (!scd30Detecte) return;

  if (scd30.dataReady()) {
    if (scd30.read()) {
      derniereTemp     = scd30.temperature;
      derniereHumidite = scd30.relative_humidity;
      dernierCO2       = scd30.CO2;
      premiereMesureOk = true;
    } else {
      Serial.println("[ERREUR] Échec de lecture des données du SCD30.");
    }
  }
}

void afficherClimat() {
  if (!scd30Detecte || !premiereMesureOk) {
    Serial.println("[ATTENTE] SCD30 non détecté ou première mesure en cours (vérifier SDA=21, SCL=22, 3V3, GND).");
    return;
  }

  Serial.println("----------------------------------------");
  Serial.print("[MESURE SCD30] Température : ");
  Serial.print(derniereTemp, 1);
  Serial.print(" °C | Humidité : ");
  Serial.print(derniereHumidite, 1);
  Serial.print(" % | CO2 (bonus) : ");
  Serial.print(dernierCO2, 0);
  Serial.println(" ppm");

  if (derniereTemp > SEUIL_CHALEUR_C) {
    Serial.println("[ALERTE] Avertissement CHALEUR (> 30 °C) !");
  } else if (derniereTemp < SEUIL_FROID_C) {
    Serial.println("[ALERTE] Avertissement FROID (< 16 °C) !");
  } else {
    Serial.println("[INFO] Confort thermique normal (16 - 30 °C).");
  }
  Serial.println("----------------------------------------");
}

void gererCommandesSerie() {
  if (!Serial.available()) return;

  char cmd = Serial.read();
  switch (cmd) {
    case 'f':
    case 'F':
      forcerPhares = !forcerPhares;
      Serial.print("[CMD] Allumage forcé (interface) : ");
      Serial.println(forcerPhares ? "ACTIVE" : "DESACTIVE");
      break;

    case 'm':
    case 'M':
      afficherClimat();
      derniereMesure = millis();
      break;
  }
}

void gererEclairage() {
  unsigned long maintenant = millis();
  int valeurLDR = analogRead(PIN_LDR);

  // Détection brute avec hystérésis
  if (valeurLDR < SEUIL_ALLUMAGE_SOMBRE) {
    ilFaitSombre = true;
  } else if (valeurLDR > SEUIL_EXTINCTION_CLAIR) {
    ilFaitSombre = false;
  }

  // Temporisation de 2 secondes avant validation de l'obscurité
  if (ilFaitSombre) {
    if (debutDetectionSombre == 0) {
      debutDetectionSombre = (maintenant == 0) ? 1 : maintenant;
      if (!obscuriteConfirmee && !forcerPhares) {
        Serial.println("[TEMPO] Obscurité détectée -> allumage dans 2 secondes...");
      }
    } else if (!obscuriteConfirmee && (maintenant - debutDetectionSombre >= DELAI_ALLUMAGE_MS)) {
      obscuriteConfirmee = true;
    }
  } else {
    if (debutDetectionSombre != 0 && !obscuriteConfirmee && !forcerPhares) {
      Serial.println("[TEMPO] Lumière revenue avant 2s -> allumage annulé.");
    }
    debutDetectionSombre = 0;
    obscuriteConfirmee = false;
  }

  bool nouvelEtat = obscuriteConfirmee || forcerPhares;

  if (maintenant - dernierAffichageLDR >= INTERVALLE_AFFICHAGE_LDR) {
    dernierAffichageLDR = maintenant;
    Serial.print("[LUMINOSITE] Valeur Grove = ");
    Serial.print(valeurLDR);
    Serial.print(" / 4095 (Allume < ");
    Serial.print(SEUIL_ALLUMAGE_SOMBRE);
    Serial.print(" | Eteint > ");
    Serial.print(SEUIL_EXTINCTION_CLAIR);
    Serial.println(")");
  }

  if (nouvelEtat != eclairageActif) {
    eclairageActif = nouvelEtat;
    Serial.print("[ECLAIRAGE] État changé -> ");
    Serial.println(eclairageActif ? "ALLUME (phares + feu arrière)" : "ETEINT");

    if (!eclairageActif) {
      digitalWrite(PIN_LED_PHARES, LOW);
      digitalWrite(PIN_LED_ARRIERE, LOW);
      etatLedArriere = false;
    } else {
      digitalWrite(PIN_LED_PHARES, HIGH);
      etatLedArriere = true;
      digitalWrite(PIN_LED_ARRIERE, HIGH);
      dernierClignotement = maintenant;
    }
  }

  if (eclairageActif) {
    if (maintenant - dernierClignotement >= INTERVALLE_CLIGNOTEMENT_MS) {
      dernierClignotement = maintenant;
      etatLedArriere = !etatLedArriere;
      digitalWrite(PIN_LED_ARRIERE, etatLedArriere ? HIGH : LOW);
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(PIN_LED_PHARES, OUTPUT);
  pinMode(PIN_LED_ARRIERE, OUTPUT);
  digitalWrite(PIN_LED_PHARES, LOW);
  digitalWrite(PIN_LED_ARRIERE, LOW);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);

  Serial.println("\n=== Mission 5 : Confort et Eclairage (SCD30 + Tempo 2s + Diag 10s) ===");

  if (!scd30.begin()) {
    Serial.println("[ERREUR] SCD30 introuvable sur le bus I2C (0x61) !");
  } else {
    scd30Detecte = true;
    Serial.println("[OK] Capteur SCD30 détecté sur I2C (0x61) !");
  }

  derniereMesure = millis() - INTERVALLE_MESURE_MS + 3000;
}

void loop() {
  mettreAJourSCD30();
  gererCommandesSerie();
  gererEclairage();

  unsigned long maintenant = millis();
  if (maintenant - derniereMesure >= INTERVALLE_MESURE_MS) {
    derniereMesure = maintenant;
    afficherClimat();
  }
}