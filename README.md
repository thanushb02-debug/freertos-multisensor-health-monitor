# freertos-multisensor-health-monitor
# Multi-Sensor Health Monitoring System (FreeRTOS on ESP32)

## Project Overview
A real-time multi-sensor health and environmental monitoring system built on the **ESP32** using **FreeRTOS**. The system concurrently monitors ECG, blood pressure (simulated via potentiometer), heart rate, SpO2, ambient temperature, and humidity, displays live readings on an **SSD1306 OLED**, publishes telemetry and alerts over **MQTT (`broker.hivemq.com`)**, and uses an **ESP32 Task Watchdog Timer (WDT)** for automatic fault recovery.

### Key FreeRTOS Features
- **Priority-Based Multi-Tasking:** Separate tasks for Alerts (Priority 5), ECG (Priority 4), HR/SpO2 & Blood Pressure (Priority 3), MQTT & Environment (Priority 2), and OLED Display (Priority 1).
- **Inter-Task Communication:** Mutex protection (`vitalsMutex`) for shared sensor data, a FreeRTOS Queue (`alertQueue`) for non-blocking alert events, and a Binary Semaphore (`wifiReadySem`) for WiFi synchronization.
- **Fault Tolerance:** Task Watchdog Timer (`10s` timeout) monitors task health and triggers a controlled system reset if any task stalls.

---

## Wiring Summary

| Component | Component Pin | ESP32 Pin | Notes |
| :--- | :--- | :--- | :--- |
| **DHT22 Sensor** | SDA / Data | `GPIO 4` | Temperature & Humidity |
| **DHT22 Sensor** | VCC / GND | `3V3` / `GND` | Power |
| **SSD1306 OLED** | SDA | `GPIO 21` | I2C Data (`0x3C`) |
| **SSD1306 OLED** | SCL | `GPIO 22` | I2C Clock |
| **SSD1306 OLED** | VCC / GND | `3V3` / `GND` | Power |
| **Potentiometer 1 (ECG)** | SIG | `GPIO 34` | Simulated ECG Analog Input |
| **Potentiometer 2 (BP)** | SIG | `GPIO 35` | Simulated Systolic/Diastolic BP |
| **Potentiometers 1 & 2** | VCC / GND | `3V3` / `GND` | Power |
| **Buzzer** | Positive (`+`) | `GPIO 5` | Audible Threshold Alert |
| **Buzzer** | Negative (`-`) | `GND` | Ground |

---

## Live Simulation & Links
- **Wokwi Live Simulation:** https://wokwi.com/projects/483409614411287553
- **MQTT Broker:** `broker.hivemq.com` (Port `1883`)
  - **Telemetry Topic:** `elevance/health/data`
  - **Alert Topic:** `elevance/health/alert`
