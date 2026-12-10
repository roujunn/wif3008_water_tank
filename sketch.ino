// WIF3008 Water Tank Control - base sketch (step 2: create the tasks)
// Board: ESP32-C3 DevKitM-1 (Wokwi). Slide potentiometer on GPIO1, LED (pump) on GPIO6.

#include <Arduino.h>

// ---------- Pins ----------
const int LEVEL_PIN = 1;   // slide potentiometer = water level sensor (0..4095)
const int PUMP_PIN  = 6;   // LED = inlet pump (HIGH = pump ON)

// ---------- Priorities (from the task table; higher number = higher priority) ----------
#define PRIO_PUMP       5   // receiver: switches pump off (critical, 50 ms deadline)
#define PRIO_LINK       4   // simulated communication link
#define PRIO_SENSOR     3   // periodic level sensor (sender)
#define PRIO_TELEMETRY  2   // periodic routine status messages (sender)
#define PRIO_ANALYTICS  1   // periodic CPU-heavy computation (creates competition)

// ---------- Periods / timing (ms) ----------
#define SENSOR_PERIOD_MS     20
#define TELEMETRY_PERIOD_MS  100
#define ANALYTICS_PERIOD_MS  200
#define ANALYTICS_COMPUTE_MS 30    // change this (or sensor compute) for the stress test
#define LINK_TX_MS           10    // fixed simulated transmission delay

// ---------- Level thresholds (12-bit ADC) ----------
#define HIGH_THRESHOLD 3700        // ~90% full -> switch pump OFF
#define LOW_THRESHOLD  2000        // ~50% full -> switch pump back ON

// ---------- Messages ----------
enum Cmd : uint8_t { CMD_PUMP_OFF, CMD_PUMP_ON, CMD_STATUS };

struct Msg {
  uint32_t id;          // unique message ID
  bool     urgent;      // urgent (alarm) or routine
  Cmd      cmd;
  int64_t  eventTimeUs; // when the sender generated the event (common board clock)
  int      level;
};

QueueHandle_t linkQueue;   // sender  -> link
QueueHandle_t pumpQueue;   // link    -> receiver
volatile uint32_t nextMsgId = 1;

// Busy-wait to create real CPU demand (vTaskDelay would BLOCK instead).
void burnCPU(uint32_t ms) {
  int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
  while (esp_timer_get_time() < end) { /* spin */ }
}

// ================= Periodic task: level sensor (sender, urgent messages) =================
void sensorTask(void *pv) {
  TickType_t lastWake = xTaskGetTickCount();
  bool pumpOn = true;
  for (;;) {
    int level = analogRead(LEVEL_PIN);
    if (pumpOn && level >= HIGH_THRESHOLD) {
      Msg m = { nextMsgId++, true, CMD_PUMP_OFF, esp_timer_get_time(), level };
      xQueueSend(linkQueue, &m, 0);
      pumpOn = false;
    } else if (!pumpOn && level <= LOW_THRESHOLD) {
      Msg m = { nextMsgId++, false, CMD_PUMP_ON, esp_timer_get_time(), level };
      xQueueSend(linkQueue, &m, 0);
      pumpOn = true;
    }
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(SENSOR_PERIOD_MS));  // fixed period, no drift
  }
}

// ================= Periodic task: telemetry (sender, routine messages) =================
void telemetryTask(void *pv) {
  TickType_t lastWake = xTaskGetTickCount();
  for (;;) {
    Msg m = { nextMsgId++, false, CMD_STATUS, esp_timer_get_time(), analogRead(LEVEL_PIN) };
    xQueueSend(linkQueue, &m, 0);
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(TELEMETRY_PERIOD_MS));
  }
}

// ================= Periodic task: analytics (CPU load) =================
void analyticsTask(void *pv) {
  TickType_t lastWake = xTaskGetTickCount();
  for (;;) {
    burnCPU(ANALYTICS_COMPUTE_MS);   // e.g. trend / filter calculation
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(ANALYTICS_PERIOD_MS));
  }
}

// ================= Event-driven task: link (simple FIFO for now; Part 3 adds policies) =================
void linkTask(void *pv) {
  Msg m;
  for (;;) {
    if (xQueueReceive(linkQueue, &m, portMAX_DELAY) == pdTRUE) {  // blocks until a message arrives
      vTaskDelay(pdMS_TO_TICKS(LINK_TX_MS));                       // simulated transmission time
      xQueueSend(pumpQueue, &m, portMAX_DELAY);                    // forward to receiver
    }
  }
}

// ================= Event-driven task: pump control (receiver) =================
void pumpTask(void *pv) {
  Msg m;
  for (;;) {
    if (xQueueReceive(pumpQueue, &m, portMAX_DELAY) == pdTRUE) {
      if (m.cmd == CMD_PUMP_OFF)      digitalWrite(PUMP_PIN, LOW);
      else if (m.cmd == CMD_PUMP_ON)  digitalWrite(PUMP_PIN, HIGH);
      int64_t done = esp_timer_get_time();
      // Temporary print. Step 5 replaces this with buffered logging.
      if (m.cmd != CMD_STATUS) {
        Serial.printf("MSG %lu %s cmd=%d event=%lld done=%lld resp=%.2f ms\n",
                      (unsigned long)m.id, m.urgent ? "URGENT" : "ROUTINE", m.cmd,
                      m.eventTimeUs, done, (done - m.eventTimeUs) / 1000.0);
      }
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PUMP_PIN, OUTPUT);
  digitalWrite(PUMP_PIN, HIGH);   // pump starts ON (tank filling)
  analogReadResolution(12);

  linkQueue = xQueueCreate(16, sizeof(Msg));
  pumpQueue = xQueueCreate(16, sizeof(Msg));

  //          function       name         stack  param  priority        handle
  xTaskCreate(pumpTask,      "PumpCtrl",  4096,  NULL,  PRIO_PUMP,      NULL);
  xTaskCreate(linkTask,      "Link",      4096,  NULL,  PRIO_LINK,      NULL);
  xTaskCreate(sensorTask,    "Sensor",    4096,  NULL,  PRIO_SENSOR,    NULL);
  xTaskCreate(telemetryTask, "Telemetry", 4096,  NULL,  PRIO_TELEMETRY, NULL);
  xTaskCreate(analyticsTask, "Analytics", 4096,  NULL,  PRIO_ANALYTICS, NULL);

  Serial.printf("Started. Tick rate = %d Hz (1 tick = %d ms)\n",
                configTICK_RATE_HZ, 1000 / configTICK_RATE_HZ);
}

void loop() {
  vTaskDelete(NULL);   // remove Arduino's loop task so it doesn't compete for the CPU
}