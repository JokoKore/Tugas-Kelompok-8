#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ESP32Servo.h>
#include <Adafruit_TCS34725.h>

const char* WIFI_SSID     = "Miss gurl";
const char* WIFI_PASSWORD = "elvir123";

// Konfigurasi EMQX Cloud 
const char* MQTT_BROKER   = "z881577a.aka.us-east-1.emqxsl.com";
const int   MQTT_PORT     = 8883;
const char* MQTT_USER     = "web_viewer";
const char* MQTT_PASS     = "iriskel8";

const char* TOPIC_LEVEL   = "Telkom/sampah/kelompok8/bin01/level";
const char* TOPIC_STATUS  = "Telkom/sampah/kelompok8/bin01/status";

//Definisi Pin ESP32
const int SERVO_PIN       = 13; 
const int IR_PIN          = 14; 
const int BUZZER_PIN      = 23; 
const int LED_PIN         = 2;  

// Pin I2C Kustom untuk Sensor Warna 
const int TCS_SDA         = 25;
const int TCS_SCL         = 26;

// Ultrasonik 1 Organik
const int TRIG_ORG        = 5;
const int ECHO_ORG        = 18;

// Ultrasonik 2 Anorganik
const int TRIG_ANORG      = 19;
const int ECHO_ANORG      = 21;

//  Kalibrasi Wadah & Ambang Deteksi Warna
const float TINGGI_WADAH_CM     = 15.0;
const float BATAS_PENUH_CM      = 5.0;
const int   AMBANG_PENUH_PERSEN = 80;
const unsigned long INTERVAL_US = 4000;

// Kenaikan minimal cahaya Clear di atas kondisi kosong 
const uint16_t KENAIKAN_CLEAR_MIN = 45;

WiFiClientSecure espClient;
PubSubClient mqttClient(espClient);
Servo pilahServo;

// mencegah saturasi cahaya LED putih saat objek berjarak 1-2 cm
Adafruit_TCS34725 tcs = Adafruit_TCS34725(TCS34725_INTEGRATIONTIME_50MS, TCS34725_GAIN_1X);

bool tcsSiap         = false;
uint16_t baseR       = 0;
uint16_t baseG       = 0;
uint16_t baseB       = 0;
uint16_t baseC       = 0;

bool irSebelumnya    = HIGH;
unsigned long waktuCekTerakhir = 0;

int persenOrgTerakhir   = 0;
int persenAnorgTerakhir = 0;
bool statusPenuhOrg     = false;
bool statusPenuhAnorg   = false;

void hubungkanWiFi() {
  Serial.print("Menghubungkan ke Wi-Fi: ");
  Serial.println(WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWi-Fi Terhubung! IP: " + WiFi.localIP().toString());
}

void hubungkanMQTT() {
  while (!mqttClient.connected()) {
    Serial.print("Menghubungkan ke EMQX Cloud... ");
    String clientId = "ESP32-BIN01-" + String(random(1000, 9999));

    if (mqttClient.connect(clientId.c_str(), MQTT_USER, MQTT_PASS)) {
      Serial.println("Terhubung!");
    } else {
      Serial.print("Gagal (rc=");
      Serial.print(mqttClient.state());
      Serial.println("), coba lagi 2 detik...");
      delay(2000);
    }
  }
}

void kalibrasiKondisiKosong() {
  if (!tcsSiap) return;
  uint32_t sumR = 0, sumG = 0, sumB = 0, sumC = 0;
  uint16_t r, g, b, c;

  for (int i = 0; i < 6; i++) {
    tcs.getRawData(&r, &g, &b, &c);
    sumR += r;
    sumG += g;
    sumB += b;
    sumC += c;
    delay(60);
  }

  baseR = sumR / 6;
  baseG = sumG / 6;
  baseB = sumB / 6;
  baseC = sumC / 6;

  Serial.printf("[Kalibrasi Kosong] Base R:%u G:%u B:%u Clear:%u\n", baseR, baseG, baseB, baseC);
}

int hitungPersenTerisi(float jarakCm) {
  if (jarakCm <= 0) return 0;
  if (jarakCm <= BATAS_PENUH_CM) return 100;
  if (jarakCm >= TINGGI_WADAH_CM) return 0;

  float persen = ((TINGGI_WADAH_CM - jarakCm) / (TINGGI_WADAH_CM - BATAS_PENUH_CM)) * 100.0;
  return constrain((int)round(persen), 0, 100);
}

void kirimLevelKeWeb(const char* itemPilah) {
  if (!mqttClient.connected()) return;

  char payload[128];
  if (itemPilah != nullptr && itemPilah[0] != '\0') {
    snprintf(payload, sizeof(payload),
             "{\"organic\":%d,\"inorganic\":%d,\"pilah\":\"%s\"}",
             persenOrgTerakhir, persenAnorgTerakhir, itemPilah);
  } else {
    snprintf(payload, sizeof(payload),
             "{\"organic\":%d,\"inorganic\":%d}",
             persenOrgTerakhir, persenAnorgTerakhir);
  }

  mqttClient.publish(TOPIC_LEVEL, payload);
  Serial.print("[MQTT Level] ");
  Serial.println(payload);
}

void kirimStatusEvent(const char* kompartemen, const char* statusText) {
  if (!mqttClient.connected()) return;

  char payload[96];
  snprintf(payload, sizeof(payload),
           "{\"compartment\":\"%s\",\"status\":\"%s\"}",
           kompartemen, statusText);

  mqttClient.publish(TOPIC_STATUS, payload);
  Serial.print("[MQTT Status] ");
  Serial.println(payload);
}

float bacaJarakCM(int trigPin, int echoPin) {
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);

  long durasi = pulseIn(echoPin, HIGH, 30000);
  if (durasi == 0) return -1.0;
  return (durasi * 0.0343) / 2.0;
}

void gerakkanServo(bool keOrganik) {
  if (keOrganik) {
    Serial.println(">>> [PEMILAH] ORGANIK -> Servo 45 derajat");
    pilahServo.write(45);
    kirimLevelKeWeb("Organik");
  } else {
    Serial.println(">>> [PEMILAH] ANORGANIK -> Servo 135 derajat");
    pilahServo.write(135);
    kirimLevelKeWeb("Anorganik");
  }

  delay(800);
  pilahServo.write(90);
  Serial.println(">>> [PEMILAH] Servo kembali ke 90 derajat (Netral)\n");
}


// 1 = ORGANIK (Coklat)
// 2 = ANORGANIK (Merah Terang / Biru Muda)
// 0 = TIDAK DIKENALI (Servo diam)
int deteksiKategoriWarna(bool gerakkanServoJikaCocok) {
  if (!tcsSiap) {
    Serial.println("[BATAL] TCS34725 tidak terdeteksi.");
    return 0;
  }

  uint32_t sumR = 0, sumG = 0, sumB = 0, sumC = 0;
  uint16_t rRaw = 0, gRaw = 0, bRaw = 0, cRaw = 0;

  for (int i = 0; i < 3; i++) {
    tcs.getRawData(&rRaw, &gRaw, &bRaw, &cRaw);
    sumR += rRaw;
    sumG += gRaw;
    sumB += bRaw;
    sumC += cRaw;
    delay(55);
  }

  uint16_t avgR = sumR / 3;
  uint16_t avgG = sumG / 3;
  uint16_t avgB = sumB / 3;
  uint16_t avgC = sumC / 3;

  // Hitung kenaikan pantulan warna benda di atas kondisi kosong
  int dR = max(0, (int)avgR - (int)baseR);
  int dG = max(0, (int)avgG - (int)baseG);
  int dB = max(0, (int)avgB - (int)baseB);
  int totalDelta = dR + dG + dB;

  float pctR, pctG, pctB;
  if (totalDelta >= 20) {
    pctR = (dR * 100.0) / totalDelta;
    pctG = (dG * 100.0) / totalDelta;
    pctB = (dB * 100.0) / totalDelta;
  } else {
    int totalRaw = max(1, (int)avgR + (int)avgG + (int)avgB);
    pctR = (avgR * 100.0) / totalRaw;
    pctG = (avgG * 100.0) / totalRaw;
    pctB = (avgB * 100.0) / totalRaw;
  }
  // anorganik
  bool isMerahTerang = (pctR >= 46.0) && ((pctR - pctG) >= 13.0) && ((pctR - pctB) >= 15.0);
  bool isBiruMuda = (pctB >= 35.5) && (pctB > pctR + 4.0);

  // ORGANIK
  bool isCoklat = (!isMerahTerang) &&
                  (pctR >= 36.0) && (pctR <= 52.0) &&
                  (pctG >= 27.0) && (pctB <= 29.0) &&
                  (pctR > pctG) && (pctG > pctB + 2.5);

  int kategori = 0;
  const char* namaWarna = "TIDAK DIKENALI (Servo Diam)";

  if (isMerahTerang) {
    kategori = 2;
    namaWarna = "MERAH TERANG -> ANORGANIK";
  } else if (isBiruMuda) {
    kategori = 2;
    namaWarna = "BIRU MUDA -> ANORGANIK";
  } else if (isCoklat) {
    kategori = 1;
    namaWarna = "COKLAT -> ORGANIK";
  }

  Serial.printf("[TCS34725] Clear:%u | R:%.1f%% G:%.1f%% B:%.1f%% => %s\n",
                avgC, pctR, pctG, pctB, namaWarna);

  if (gerakkanServoJikaCocok && kategori != 0) {
    gerakkanServo(kategori == 1);
  }

  return kategori;
}

void tungguDanPilahDenganTCS34725() {
  if (!tcsSiap) {
    Serial.println("[BATAL] TCS34725 tidak terdeteksi! Servo diam.");
    return;
  }

  Serial.println("[IR SIAGA] Benda masuk, dekatkan 1-2 cm ke lensa TCS34725...");

  uint16_t rRaw = 0, gRaw = 0, bRaw = 0, cRaw = 0;
  bool objekTerdeteksi = false;
  unsigned long mulaiTunggu = millis();

  while (millis() - mulaiTunggu < 4000) {
    mqttClient.loop();
    tcs.getRawData(&rRaw, &gRaw, &bRaw, &cRaw);

    if (cRaw >= (baseC + KENAIKAN_CLEAR_MIN)) {
      delay(250);
      tcs.getRawData(&rRaw, &gRaw, &bRaw, &cRaw);
      if (cRaw >= (baseC + KENAIKAN_CLEAR_MIN)) {
        objekTerdeteksi = true;
        break;
      }
    }
    delay(40);
  }

  if (!objekTerdeteksi) {
    Serial.printf("[BATAL] Objek kurang dekat ke TCS34725 (Clear=%u, Base=%u). Servo diam.\n\n",
                  cRaw, baseC);
    return;
  }

  deteksiKategoriWarna(true);
}

void setup() {
  Serial.begin(115200);
  delay(300);
  randomSeed(micros());

  pinMode(IR_PIN, INPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_PIN, OUTPUT);

  pinMode(TRIG_ORG, OUTPUT);
  pinMode(ECHO_ORG, INPUT);
  pinMode(TRIG_ANORG, OUTPUT);
  pinMode(ECHO_ANORG, INPUT);

  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(LED_PIN, LOW);

  Wire.begin(TCS_SDA, TCS_SCL);
  if (tcs.begin(0x29, &Wire)) {
    tcsSiap = true;
    Serial.println("TCS34725 terdeteksi pada SDA=D25, SCL=D26!");
    kalibrasiKondisiKosong();
  } else {
    tcsSiap = false;
    Serial.println("[PERINGATAN] TCS34725 tidak ditemukan! Cek kabel VIN(3V3), GND, SDA(D25), SCL(D26).");
  }

  ESP32PWM::allocateTimer(0);
  pilahServo.setPeriodHertz(50);
  pilahServo.attach(SERVO_PIN, 500, 2400);
  pilahServo.write(90);

  hubungkanWiFi();

  espClient.setInsecure();
  mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
  hubungkanMQTT();

  irSebelumnya = digitalRead(IR_PIN);
  Serial.println("=== SIAP: Coklat (Organik) | Merah Terang & Biru Muda (Anorganik) ===");
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    hubungkanWiFi();
  }
  if (!mqttClient.connected()) {
    hubungkanMQTT();
  }
  mqttClient.loop();

  bool irSekarang = digitalRead(IR_PIN);
  if (irSebelumnya == HIGH && irSekarang == LOW) {
    delay(60);
    if (digitalRead(IR_PIN) == LOW) {
      tungguDanPilahDenganTCS34725();

      while (digitalRead(IR_PIN) == LOW) {
        mqttClient.loop();
        delay(10);
      }
      delay(200);
    }
  }
  irSebelumnya = irSekarang;

  // Perintah Serial Monitor:
  // 't' = tes baca warna benda saat ini tanpa menggerakkan servo
  // 'c' = kalibrasi ulang kondisi kosong
  // '1' = tes servo Organik, '2' = tes servo Anorganik
  if (Serial.available() > 0) {
    char cmd = Serial.read();
    if (cmd == 't' || cmd == 'T') deteksiKategoriWarna(false);
    else if (cmd == 'c' || cmd == 'C') kalibrasiKondisiKosong();
    else if (cmd == '1') gerakkanServo(true);
    else if (cmd == '2') gerakkanServo(false);
  }

  if (millis() - waktuCekTerakhir >= INTERVAL_US) {
    waktuCekTerakhir = millis();

    float jarakOrg = bacaJarakCM(TRIG_ORG, ECHO_ORG);
    delay(25);
    float jarakAnorg = bacaJarakCM(TRIG_ANORG, ECHO_ANORG);

    persenOrgTerakhir   = hitungPersenTerisi(jarakOrg);
    persenAnorgTerakhir = hitungPersenTerisi(jarakAnorg);

    Serial.print("Organik: ");
    Serial.print(jarakOrg > 0 ? String(jarakOrg, 1) + " cm (" + String(persenOrgTerakhir) + "%)" : "ERR");
    Serial.print(" | Anorganik: ");
    Serial.println(jarakAnorg > 0 ? String(jarakAnorg, 1) + " cm (" + String(persenAnorgTerakhir) + "%)" : "ERR");

    bool penuhOrgSekarang   = (persenOrgTerakhir >= AMBANG_PENUH_PERSEN);
    bool penuhAnorgSekarang = (persenAnorgTerakhir >= AMBANG_PENUH_PERSEN);

    if (penuhOrgSekarang && !statusPenuhOrg) {
      statusPenuhOrg = true;
      kirimStatusEvent("organic", "FULL");
    } else if (!penuhOrgSekarang && statusPenuhOrg && persenOrgTerakhir < 20) {
      statusPenuhOrg = false;
      kirimStatusEvent("organic", "EMPTIED");
    }

    if (penuhAnorgSekarang && !statusPenuhAnorg) {
      statusPenuhAnorg = true;
      kirimStatusEvent("inorganic", "FULL");
    } else if (!penuhAnorgSekarang && statusPenuhAnorg && persenAnorgTerakhir < 20) {
      statusPenuhAnorg = false;
      kirimStatusEvent("inorganic", "EMPTIED");
    }

    if (penuhOrgSekarang || penuhAnorgSekarang) {
      digitalWrite(BUZZER_PIN, HIGH);
      digitalWrite(LED_PIN, HIGH);
    } else {
      digitalWrite(BUZZER_PIN, LOW);
      digitalWrite(LED_PIN, LOW);
    }

    kirimLevelKeWeb("");
  }

  delay(5);
}