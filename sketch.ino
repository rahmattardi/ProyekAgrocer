#define BLYNK_TEMPLATE_ID   "TMPL6J1cXKqCV"
#define BLYNK_TEMPLATE_NAME "Pemantauan Area Receiving"
#define BLYNK_AUTH_TOKEN    "QWec6e3w2HL3tlf9aqo2L9s5vSweb8Gc"
#define BLYNK_PRINT Serial

#include <WiFi.h>
#include <WiFiClient.h>
#include <BlynkSimpleEsp32.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ESP32Servo.h>

const char* WIFI_SSID     = "Projek Agrocer";
const char* WIFI_PASSWORD = "PT Syngenta";
const char* MQTT_SERVER   = "broker.emqx.io";
const int   MQTT_PORT     = 1883;
const char* MQTT_TOPIC    = "syngenta/burung/data";

#define PIN_PIR    13
#define PIN_TRIG    5
#define PIN_ECHO   18
#define PIN_BUZZER 25
#define PIN_LED     4
#define PIN_LDR    34
#define PIN_SERVO  14
#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT  64
#define OLED_ADDRESS  0x3C

#define DEFAULT_BATAS_JARAK   150
#define DEFAULT_BATAS_LUX     250
#define WAKTU_KONFIRMASI_MS   500
#define INTERVAL_SERVO_MS     400
#define INTERVAL_KIRIM_MS    2000
#define INTERVAL_MQTT_RETRY  5000
#define JARAK_TIMEOUT_CM      999

WiFiClient   espClient;
PubSubClient mqttClient(espClient);
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
Servo        myservo;

struct SistemState {
  int           jarakCm          = JARAK_TIMEOUT_CM;
  long          nilaiLux         = 0;
  bool          adaGerakan       = false;
  bool          siangHari        = false;
  bool          deteksiHama      = false;
  bool          prosesKonfirmasi = false;
  unsigned long waktuMulaiDeteksi = 0;
  bool          posisiServo90    = false;
  bool          buzzerBunyi      = false;
  String        statusSistem     = "AMAN";
};

SistemState state;
struct BlynkKontrol {
  int  batasJarak   = DEFAULT_BATAS_JARAK;
  int  batasLux     = DEFAULT_BATAS_LUX;
  bool manualBuzzer = false;
};

BlynkKontrol kontrol;
unsigned long lastMsg              = 0;
unsigned long lastMqttReconnect    = 0;
unsigned long lastServoMove        = 0;
BLYNK_CONNECTED() {
  Blynk.syncVirtual(V0);
  Blynk.syncVirtual(V5);
  Blynk.syncVirtual(V6);
}
BLYNK_WRITE(V0) {
  kontrol.batasJarak = constrain(param.asInt(), 0, 400);
}
BLYNK_WRITE(V5) {
  kontrol.manualBuzzer = (param.asInt() == 1);
}
BLYNK_WRITE(V6) {
  kontrol.batasLux = param.asInt();
}

void oledPrint(const char* line1, const char* line2 = "", const char* line3 = "") {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0,  0); display.println(line1);
  display.setCursor(0, 20); display.println(line2);
  display.setCursor(0, 40); display.println(line3);
  display.display();
}
void setup_wifi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting WiFi");
  int counter = 0;
  while (WiFi.status() != WL_CONNECTED && counter < 40) {
    delay(500);
    Serial.print(".");
    counter++;
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(0,  0); display.println("Connecting WiFi...");
    display.setCursor(0, 20); display.println(WIFI_SSID);
    display.setCursor(0, 40);
    for (int i = 0; i < (counter % 16); i++) display.print(".");
    display.display();
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi Connected: " + WiFi.localIP().toString());
    oledPrint("WiFi Connected!", WiFi.localIP().toString().c_str());
    delay(1000);
  } else {
    Serial.println("\nWiFi GAGAL. Coba ulang...");
    oledPrint("WiFi GAGAL!", "Retrying...");
    delay(2000);
  }
}
void mqtt_reconnect() {
  String clientId = "ESP32_Syngenta_" + String(random(0xffff), HEX);
  Serial.print("Attempting MQTT...");
  if (mqttClient.connect(clientId.c_str())) {
    Serial.println(" Connected.");
  } else {
    Serial.print(" Failed, rc=");
    Serial.println(mqttClient.state());
  }
}

void bacaSensor() {
  state.adaGerakan = (digitalRead(PIN_PIR) == HIGH);
  int rawLDR     = analogRead(PIN_LDR);
  state.nilaiLux = constrain(map(rawLDR, 4095, 0, 0, 100000), 0, 100000);
  state.siangHari = (state.nilaiLux >= kontrol.batasLux);
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  long durasi = pulseIn(PIN_ECHO, HIGH, 15000);
  int  jarak  = (int)(durasi * 0.034 / 2);
  state.jarakCm = (durasi == 0 || jarak <= 0 || jarak > 400) ? JARAK_TIMEOUT_CM : jarak;
}

void prosesDeteksi(unsigned long now) {
  bool kriteriaHamaTercapai = (state.adaGerakan && state.jarakCm <= kontrol.batasJarak);
  if (kriteriaHamaTercapai) {
    if (!state.prosesKonfirmasi) {
      state.prosesKonfirmasi   = true;
      state.waktuMulaiDeteksi  = now;
      state.deteksiHama        = false;
    } else {
      if (now - state.waktuMulaiDeteksi >= WAKTU_KONFIRMASI_MS) {
        state.deteksiHama = true;
      }
    }
  } else {
    state.prosesKonfirmasi = false;
    state.deteksiHama      = false;
  }
}

void updateStatus() {
  if (state.deteksiHama) {
    state.statusSistem = "TERDETEKSI";
  } else if (state.prosesKonfirmasi) {
    state.statusSistem = "MENGECEK";
  } else if (!state.siangHari) {
    state.statusSistem = "MALAM";
  } else {
    state.statusSistem = "AMAN";
  }
}

void kontrolAktuator(unsigned long now) {
  bool aktuatorBolehAktif = (state.deteksiHama && state.siangHari);
  if (aktuatorBolehAktif) {
    digitalWrite(PIN_LED, HIGH);
    if (now - lastServoMove >= INTERVAL_SERVO_MS) {
      lastServoMove         = now;
      state.posisiServo90   = !state.posisiServo90;
      myservo.write(state.posisiServo90 ? 90 : 0);
    }
    state.buzzerBunyi = kontrol.manualBuzzer;
  } else {
    digitalWrite(PIN_LED, LOW);
    if (state.posisiServo90) {
      state.posisiServo90 = false;
      myservo.write(0);
    }
    state.buzzerBunyi = false;
  }
  digitalWrite(PIN_BUZZER, state.buzzerBunyi ? HIGH : LOW);
}

void updateOLED() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.println("SYNGENTA PROTOTYPE");
  display.drawLine(0, 10, 128, 10, WHITE);
  display.setCursor(0, 15);
  display.print("Lux   : "); display.println(state.nilaiLux);
  display.print("Jarak : ");
  if (state.jarakCm == JARAK_TIMEOUT_CM) display.println(">400 cm");
  else { display.print(state.jarakCm); display.println(" cm"); }
  display.print("PIR   : ");
  display.println(state.adaGerakan ? "GERAKAN" : "AMAN");
  display.print("Buzzer: ");
  display.println(state.buzzerBunyi ? "ON" : "OFF");
  display.setTextSize(2);
  display.setCursor(0, 48);
  display.println(state.statusSistem);
  display.display();
}

void kirimData() {
  int jarakKirim = (state.jarakCm == JARAK_TIMEOUT_CM) ? 400 : state.jarakCm;
  int buzzerInt  = state.buzzerBunyi ? 1 : 0;
  if (mqttClient.connected()) {
    String payload =
      "{\"jarak\":"   + String(jarakKirim)        +
      ",\"lux\":"    + String(state.nilaiLux)     +
      ",\"gerakan\":" + String(state.adaGerakan ? 1 : 0) +
      ",\"status\":\"" + state.statusSistem + "\"}";
    mqttClient.publish(MQTT_TOPIC, payload.c_str());
  }
  Blynk.virtualWrite(V1, jarakKirim);
  Blynk.virtualWrite(V2, state.siangHari ? 1 : 0);
  Blynk.virtualWrite(V3, state.statusSistem);
  Blynk.virtualWrite(V4, buzzerInt);
  Blynk.virtualWrite(V7, (int)state.nilaiLux);
}

void setup() {
  Serial.begin(115200);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS)) {
    Serial.println(F("OLED gagal init!"));
  }
  display.clearDisplay();
  display.setTextColor(WHITE);
  display.setTextSize(1);
  setup_wifi();
  Blynk.config(BLYNK_AUTH_TOKEN);
  mqttClient.setServer(MQTT_SERVER, MQTT_PORT);
  pinMode(PIN_PIR,    INPUT);
  pinMode(PIN_TRIG,   OUTPUT);
  pinMode(PIN_ECHO,   INPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED,    OUTPUT);
  myservo.attach(PIN_SERVO);
  myservo.write(0);
  digitalWrite(PIN_BUZZER, LOW);
  Serial.println("System Ready.");
}

void loop() {
  unsigned long now = millis();
  if (WiFi.status() != WL_CONNECTED) {
    setup_wifi();
    return;
  }
  Blynk.run();
  if (!mqttClient.connected()) {
    if (now - lastMqttReconnect > INTERVAL_MQTT_RETRY) {
      lastMqttReconnect = now;
      mqtt_reconnect();
    }
  } else {
    mqttClient.loop();
  }
  bacaSensor();
  prosesDeteksi(now);
  updateStatus();
  kontrolAktuator(now);
  updateOLED();
  if (now - lastMsg >= INTERVAL_KIRIM_MS) {
    lastMsg = now;
    kirimData();
  }
  delay(10);
}