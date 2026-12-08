#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ESP32Servo.h>

// --- Konfigurasi Wi-Fi & MQTT (Harus cocok dengan HTML) ---
const char* WIFI_SSID     = "Miss gurl";
const char* WIFI_PASSWORD = "elvir123";
const char* MQTT_BROKER   = "broker.hivemq.com";
const int   MQTT_PORT     = 1883; // Port TCP untuk ESP32 (Web HTML pakai 8884 WSS)
const char* MQTT_TOPIC    = "kampus/smartbin/josua";

// --- Definisi Pin ESP32 ---
const int SERVO_PIN     = 13; // Signal Servo SG90`
const int TRIGGER_PIN   = 14; // Kabel D14 (tempel ke GND untuk memicu servo)
const int BUZZER_PIN    = 23; // Active Buzzer (+)
const int LED_PIN       = 2;  // LED bawaan board ESP32

// Ultrasonik #1 (Organik)
const int TRIG_ORG      = 5;
const int ECHO_ORG      = 18;

// Ultrasonik #2 (Anorganik)
const int TRIG_ANORG    = 19;
const int ECHO_ANORG    = 21;

// --- Kalibrasi Tinggi Wadah Sampah (Sesuaikan dengan tinggi tempat sampahmu) ---
const float TINGGI_WADAH_CM     = 30.0; // Jarak sensor ke dasar wadah saat kosong (0%)
const float BATAS_PENUH_CM      = 5.0;  // Jarak <= 5 cm dianggap 100% PENUH
const unsigned long INTERVAL_US = 2000; // Kirim update sensor tiap 2 detik

WiFiClient espClient;
PubSubClient mqttClient(espClient);
Servo pilahServo;

bool giliranOrganik = true;
bool pinSebelumnya  = HIGH;
unsigned long waktuCekTerakhir = 0;

float jarakOrgTerakhir   = -1.0;
float jarakAnorgTerakhir = -1.0;

void hubungkanWiFi() {
  Serial.print("Menghubungkan ke Wi-Fi: ");
  Serial.println(WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWi-Fi Terhubung! IP ESP32: " + WiFi.localIP().toString());
}

void hubungkanMQTT() {
  while (!mqttClient.connected()) {
    Serial.print("Menghubungkan ke MQTT Broker... ");
    // ID acak agar tidak bentrok dengan pengguna lain di public broker HiveMQ
    String clientId = "ESP32-SmartBin-Josua-" + String(random(1000, 9999));

    if (mqttClient.connect(clientId.c_str())) {
      Serial.println("Terhubung!");
    } else {
      Serial.print("Gagal (rc=");
      Serial.print(mqttClient.state());
      Serial.println("), coba lagi 2 detik...");
      delay(2000);
    }
  }
}

int hitungPersenKapasitas(float jarakCm) {
  if (jarakCm <= 0) return 0; // Jika sensor belum terbaca (ERR)
  if (jarakCm <= BATAS_PENUH_CM) return 100;
  if (jarakCm >= TINGGI_WADAH_CM) return 0;

  float persen = ((TINGGI_WADAH_CM - jarakCm) / (TINGGI_WADAH_CM - BATAS_PENUH_CM)) * 100.0;
  return constrain((int)round(persen), 0, 100);
}

const char* tentukanStatusWadah(float jarakCm, int persen) {
  if (jarakCm <= 0) return "KOSONG";
  if (jarakCm <= BATAS_PENUH_CM || persen >= 95) return "PENUH";
  if (persen > 10) return "TERISI";
  return "KOSONG";
}

void kirimDataKeWeb(const char* itemTerakhir) {
  if (!mqttClient.connected()) return;

  int persenOrg   = hitungPersenKapasitas(jarakOrgTerakhir);
  int persenAnorg = hitungPersenKapasitas(jarakAnorgTerakhir);

  const char* statusOrg   = tentukanStatusWadah(jarakOrgTerakhir, persenOrg);
  const char* statusAnorg = tentukanStatusWadah(jarakAnorgTerakhir, persenAnorg);

  // Format JSON sesuai dengan script di index.html
  char payload[220];
  snprintf(payload, sizeof(payload),
           "{\"organik_status\":\"%s\",\"organik_persen\":%d,"
           "\"anorganik_status\":\"%s\",\"anorganik_persen\":%d,"
           "\"terakhir\":\"%s\"}",
           statusOrg, persenOrg, statusAnorg, persenAnorg, itemTerakhir);

  mqttClient.publish(MQTT_TOPIC, payload);
  Serial.print("[MQTT Publish] ");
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
    Serial.println("\n>>> [PEMILAH] Sampah ORGANIK -> Servo 45 derajat");
    pilahServo.write(45);
    kirimDataKeWeb("Organik"); // Langsung update "Sampah Terakhir Dipilah" di web
  } else {
    Serial.println("\n>>> [PEMILAH] Sampah ANORGANIK -> Servo 135 derajat");
    pilahServo.write(135);
    kirimDataKeWeb("Anorganik"); // Langsung update "Sampah Terakhir Dipilah" di web
  }

  delay(1500);
  pilahServo.write(90);
  Serial.println(">>> [PEMILAH] Servo kembali ke 90 derajat (Netral)\n");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  randomSeed(micros());

  pinMode(TRIGGER_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_PIN, OUTPUT);

  pinMode(TRIG_ORG, OUTPUT);
  pinMode(ECHO_ORG, INPUT);
  pinMode(TRIG_ANORG, OUTPUT);
  pinMode(ECHO_ANORG, INPUT);

  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(LED_PIN, LOW);

  ESP32PWM::allocateTimer(0);
  pilahServo.setPeriodHertz(50);
  pilahServo.attach(SERVO_PIN, 500, 2400);
  pilahServo.write(90);

  hubungkanWiFi();
  mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
  hubungkanMQTT();

  pinSebelumnya = digitalRead(TRIGGER_PIN);
  Serial.println("=== SISTEM SMART WASTE BIN + MQTT LIVE SIAP ===");
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    hubungkanWiFi();
  }
  if (!mqttClient.connected()) {
    hubungkanMQTT();
  }
  mqttClient.loop();

  // 1. Deteksi sentuhan kabel D14 ke GND
  bool pinSekarang = digitalRead(TRIGGER_PIN);
  if (pinSebelumnya == HIGH && pinSekarang == LOW) {
    delay(60);
    if (digitalRead(TRIGGER_PIN) == LOW) {
      gerakkanServo(giliranOrganik);
      giliranOrganik = !giliranOrganik;

      while (digitalRead(TRIGGER_PIN) == LOW) {
        mqttClient.loop();
        delay(10);
      }
      delay(150);
    }
  }
  pinSebelumnya = pinSekarang;

  // 2. Kontrol cadangan dari Serial Monitor ('1' / '2')
  if (Serial.available() > 0) {
    char cmd = Serial.read();
    if (cmd == '1') gerakkanServo(true);
    else if (cmd == '2') gerakkanServo(false);
  }

  // 3. Baca kedua ultrasonik, kontrol buzzer, dan kirim data kapasitas tiap 2 detik
  if (millis() - waktuCekTerakhir >= INTERVAL_US) {
    waktuCekTerakhir = millis();

    jarakOrgTerakhir = bacaJarakCM(TRIG_ORG, ECHO_ORG);
    delay(30);
    jarakAnorgTerakhir = bacaJarakCM(TRIG_ANORG, ECHO_ANORG);

    Serial.print("Organik: ");
    Serial.print(jarakOrgTerakhir > 0 ? String(jarakOrgTerakhir, 1) + " cm" : "ERR");
    Serial.print(" | Anorganik: ");
    Serial.println(jarakAnorgTerakhir > 0 ? String(jarakAnorgTerakhir, 1) + " cm" : "ERR");

    bool organikPenuh   = (jarakOrgTerakhir > 0 && jarakOrgTerakhir <= BATAS_PENUH_CM);
    bool anorganikPenuh = (jarakAnorgTerakhir > 0 && jarakAnorgTerakhir <= BATAS_PENUH_CM);

    if (organikPenuh || anorganikPenuh) {
      digitalWrite(BUZZER_PIN, HIGH);
      digitalWrite(LED_PIN, HIGH);
    } else {
      digitalWrite(BUZZER_PIN, LOW);
      digitalWrite(LED_PIN, LOW);
    }

    // Tanda "-" agar teks "Sampah Terakhir Dipilah" di web tidak tertimpa
    kirimDataKeWeb("-");
  }

  delay(10);
}