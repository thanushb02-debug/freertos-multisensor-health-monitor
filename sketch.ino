/*
  Multi-Sensor Expansion Using FreeRTOS (Concurrent System Design)
  Board: ESP32 DevKit | Works on Arduino-ESP32 core 2.x and 3.x

  Tasks: ECG, Blood Pressure, HR/SpO2, Environment, MQTT, Alert, Display
  IPC  : Mutex (shared vitals), Queue (alerts), Binary semaphore (WiFi ready)
  Safety: Task watchdog timer (TWDT) + WiFi/MQTT reconnect logic
*/

#include <WiFi.h>
#include <PubSubClient.h>
#include <DHT.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <esp_task_wdt.h>

// ---------- Config ----------
const char* WIFI_SSID   = "Wokwi-GUEST";   // change for real hardware
const char* WIFI_PASS   = "";
const char* MQTT_HOST   = "broker.hivemq.com";
const int   MQTT_PORT   = 1883;
const char* TOPIC_DATA  = "elevance/health/data";
const char* TOPIC_ALERT = "elevance/health/alert";

#define ECG_PIN       34
#define BP_PIN        35
#define DHT_PIN       4
#define BUZZER_PIN    5
#define WDT_TIMEOUT_S 10

// ---------- Shared data ----------
struct Vitals {
  float ecg  = 0;
  int   sys  = 0, dia = 0;
  int   hr   = 0, spo2 = 0;
  float temp = 0, hum = 0;
};
Vitals vitals;

struct AlertMsg { char text[48]; };

SemaphoreHandle_t vitalsMutex;   // protects 'vitals'
SemaphoreHandle_t mqttMutex;     // PubSubClient is not thread-safe
SemaphoreHandle_t wifiReadySem;  // binary semaphore: WiFi is up
QueueHandle_t     alertQueue;    // sensor tasks -> alert task

DHT dht(DHT_PIN, DHT22);
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

// ---------- Helpers ----------
// Rate-limited, non-blocking alert sender (same alert at most every 5 s)
void raiseAlert(const char* msg) {
  static char lastMsg[48] = "";
  static uint32_t lastTime = 0;
  uint32_t now = millis();
  if (strcmp(lastMsg, msg) == 0 && now - lastTime < 5000) return;
  strncpy(lastMsg, msg, sizeof(lastMsg) - 1);
  lastMsg[sizeof(lastMsg) - 1] = '\0';
  lastTime = now;

  AlertMsg a;
  strncpy(a.text, msg, sizeof(a.text) - 1);
  a.text[sizeof(a.text) - 1] = '\0';
  xQueueSend(alertQueue, &a, 0);
}

void setupWatchdog() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  esp_task_wdt_config_t cfg;
  cfg.timeout_ms     = WDT_TIMEOUT_S * 1000;
  cfg.idle_core_mask = 0;      // don't watch idle tasks
  cfg.trigger_panic  = true;   // reboot if a task hangs
  esp_task_wdt_reconfigure(&cfg);
#else
  esp_task_wdt_init(WDT_TIMEOUT_S, true);
#endif
}

// ---------- Tasks ----------
void ecgTask(void*) {
  esp_task_wdt_add(NULL);
  TickType_t last = xTaskGetTickCount();
  for (;;) {
    float v = analogRead(ECG_PIN) * 3.3f / 4095.0f;
    if (xSemaphoreTake(vitalsMutex, pdMS_TO_TICKS(20))) {
      vitals.ecg = v;
      xSemaphoreGive(vitalsMutex);
    }
    esp_task_wdt_reset();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(50));   // fixed 20 Hz sampling
  }
}

void bpTask(void*) {
  esp_task_wdt_add(NULL);
  for (;;) {
    int raw = analogRead(BP_PIN);                // simulated with potentiometer
    int sys = map(raw, 0, 4095, 90, 180);
    int dia = map(raw, 0, 4095, 60, 120);
    if (xSemaphoreTake(vitalsMutex, pdMS_TO_TICKS(50))) {
      vitals.sys = sys;
      vitals.dia = dia;
      xSemaphoreGive(vitalsMutex);
    }
    if (sys > 140 || dia > 90) raiseAlert("HIGH BLOOD PRESSURE");
     esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

void hrSpo2Task(void*) {
  esp_task_wdt_add(NULL);
  for (;;) {
    // TODO: replace with real MAX30102 readings from your earlier project
    int hr   = random(60, 110);
    int spo2 = random(92, 100);
    if (xSemaphoreTake(vitalsMutex, pdMS_TO_TICKS(50))) {
      vitals.hr = hr;
      vitals.spo2 = spo2;
      xSemaphoreGive(vitalsMutex);
    }
    if (spo2 < 94) raiseAlert("LOW SPO2");
    if (hr > 100)  raiseAlert("HIGH HEART RATE");
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

void envTask(void*) {
  esp_task_wdt_add(NULL);
  for (;;) {
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    if (!isnan(t) && !isnan(h) &&
        xSemaphoreTake(vitalsMutex, pdMS_TO_TICKS(50))) {
      vitals.temp = t;
      vitals.hum = h;
      xSemaphoreGive(vitalsMutex);
    }
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}

void alertTask(void*) {
  esp_task_wdt_add(NULL);
  AlertMsg a;
  for (;;) {
    // Block up to 1 s so the watchdog is still fed when there are no alerts
    if (xQueueReceive(alertQueue, &a, pdMS_TO_TICKS(1000)) == pdTRUE) {
      Serial.printf("ALERT: %s\n", a.text);
      digitalWrite(BUZZER_PIN, HIGH);
      if (xSemaphoreTake(mqttMutex, pdMS_TO_TICKS(200))) {
        if (mqtt.connected()) mqtt.publish(TOPIC_ALERT, a.text);
        xSemaphoreGive(mqttMutex);
      }
      vTaskDelay(pdMS_TO_TICKS(300));
      digitalWrite(BUZZER_PIN, LOW);
    }
    esp_task_wdt_reset();
  }
}

void displayTask(void*) {
  esp_task_wdt_add(NULL);
  for (;;) {
    Vitals v;
    if (xSemaphoreTake(vitalsMutex, pdMS_TO_TICKS(50))) {
      v = vitals;
      xSemaphoreGive(vitalsMutex);
    }
    oled.clearDisplay();
    oled.setCursor(0, 0);
    oled.printf("HR:%d SpO2:%d%%\n", v.hr, v.spo2);
    oled.printf("BP:%d/%d\n", v.sys, v.dia);
    oled.printf("ECG:%.2fV\n", v.ecg);
    oled.printf("T:%.1fC H:%.0f%%\n", v.temp, v.hum);
    oled.display();
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

void mqttTask(void*) {
  esp_task_wdt_add(NULL);
  // Wait (while still feeding the watchdog) until WiFi is ready
  while (xSemaphoreTake(wifiReadySem, pdMS_TO_TICKS(1000)) != pdTRUE) {
    esp_task_wdt_reset();
  }
  mqtt.setServer(MQTT_HOST, MQTT_PORT);

  for (;;) {
    if (WiFi.status() != WL_CONNECTED) WiFi.reconnect();

    if (xSemaphoreTake(mqttMutex, pdMS_TO_TICKS(500))) {
      if (!mqtt.connected()) mqtt.connect("esp32-health-elevance-01");
      if (mqtt.connected()) {
        Vitals v;
        if (xSemaphoreTake(vitalsMutex, pdMS_TO_TICKS(50))) {
          v = vitals;
          xSemaphoreGive(vitalsMutex);
        }
        char buf[200];
        snprintf(buf, sizeof(buf),
                 "{\"hr\":%d,\"spo2\":%d,\"sys\":%d,\"dia\":%d,"
                 "\"ecg\":%.2f,\"temp\":%.1f,\"hum\":%.0f}",
                 v.hr, v.spo2, v.sys, v.dia, v.ecg, v.temp, v.hum);
        mqtt.publish(TOPIC_DATA, buf);
        mqtt.loop();
      }
      xSemaphoreGive(mqttMutex);
    }
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}

// ---------- Setup ----------
void setup() {
  Serial.begin(115200);
  pinMode(BUZZER_PIN, OUTPUT);
  dht.begin();
  oled.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  oled.setTextColor(WHITE);
  oled.setTextSize(1);

  vitalsMutex  = xSemaphoreCreateMutex();
  mqttMutex    = xSemaphoreCreateMutex();
  wifiReadySem = xSemaphoreCreateBinary();
  alertQueue   = xQueueCreate(10, sizeof(AlertMsg));

  setupWatchdog();

  Serial.print("Connecting WiFi");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(300);
    Serial.print(".");
  }
  Serial.println(WiFi.status() == WL_CONNECTED ? " connected" : " FAILED (will retry)");
  xSemaphoreGive(wifiReadySem);

  //                         function     name      stack  arg  prio handle core
  xTaskCreatePinnedToCore(alertTask,   "Alert",   3072, NULL, 5, NULL, 1);
  xTaskCreatePinnedToCore(ecgTask,     "ECG",     3072, NULL, 4, NULL, 1);
  xTaskCreatePinnedToCore(hrSpo2Task,  "HRSpO2",  3072, NULL, 3, NULL, 1);
  xTaskCreatePinnedToCore(bpTask,      "BP",      3072, NULL, 3, NULL, 1);
  xTaskCreatePinnedToCore(mqttTask,    "MQTT",    6144, NULL, 2, NULL, 0);
  xTaskCreatePinnedToCore(envTask,     "Env",     3072, NULL, 2, NULL, 1);
  xTaskCreatePinnedToCore(displayTask, "Display", 4096, NULL, 1, NULL, 1);
}

void loop() {
  vTaskDelay(portMAX_DELAY);   // all work happens in FreeRTOS tasks
}
