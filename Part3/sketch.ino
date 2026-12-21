// =====================================================================
//  WIF3008 Water Tank Control - main sketch
//  Board: ESP32-C3 DevKitM-1 (Wokwi). Slide potentiometer on GPIO1, LED (pump) on GPIO6.
//
//  HOW TO READ THE MARKERS IN THIS FILE
//    [TEST SETTING]  -> values you may change between test runs (record them in the report)
//    [PART 3 ZONE]   -> Part 3 may edit this section (queues, link, test sender)
//    [LOCKED]        -> do NOT change without telling the whole group
// =====================================================================

#include <Arduino.h>

// =====================================================================
//  [TEST SETTING] Change ONLY these values between runs.
// =====================================================================

// ---- Part 2: normal vs stress (change ONE value only: SENSOR_COMPUTE_MS) ----
#define SENSOR_COMPUTE_MS     1     // normal = 1 ms, stress = 17 ms
#define TELEMETRY_COMPUTE_MS  2     // keep fixed
#define ANALYTICS_COMPUTE_MS  30    // keep fixed

// ---- Measuring execution time C (prints C_MEASURE lines at startup) ----
#define MEASURE_C_AT_START    1     // 1 = measure and print C before tasks start, 0 = skip

// ---- Part 3: message policy and workload (added by Part 3) ----
#define FIFO          0
#define URGENT_FIRST  1
#define POLICY        FIFO   // FIFO or URGENT_FIRST
#define PART2_RUN         0
#define PART3_WORKLOAD_A  1   // lecturer example: R at 0 ms, R at 2 ms, U at 4 ms
#define PART3_WORKLOAD_B  2   // backlog: R at 0, 1, 2, 3 ms, U at 5 ms
#define TEST_MODE         PART3_WORKLOAD_B   // PART2_RUN, PART3_WORKLOAD_A or PART3_WORKLOAD_B
#define TEST_START_MS     1015  // Part 3 test t = 0, in ticks after startTick (5 ms after a sensor release)
#define URGENT_DEADLINE_MS 20   // same urgent deadline for both policies

// =====================================================================
//  [LOCKED] Fixed design values (from the task table / timing requirement)
// =====================================================================

// ---- Pins ----
const int LEVEL_PIN = 1;   // slide potentiometer = water level sensor (0..4095)
const int PUMP_PIN  = 6;   // LED = inlet pump (HIGH = pump ON)

// ---- Priorities (higher number = higher priority) ----
#define PRIO_PUMP       5   // receiver: switches pump off (critical, 50 ms deadline)
#define PRIO_LINK       4   // simulated communication link
#define PRIO_SENSOR     3   // periodic level sensor (sender)
#define PRIO_TELEMETRY  2   // periodic routine status messages (sender)
#define PRIO_ANALYTICS  1   // periodic CPU-heavy computation

// ---- Periods / timing (ms) ----
#define SENSOR_PERIOD_MS     20
#define TELEMETRY_PERIOD_MS  100
#define ANALYTICS_PERIOD_MS  200
#define LINK_TX_MS           10    // fixed simulated transmission delay

// ---- Level thresholds (12-bit ADC) ----
#define HIGH_THRESHOLD 3700        // ~90% full -> switch pump OFF
#define LOW_THRESHOLD  2000        // ~50% full -> switch pump back ON

// ---- Message format (shared by Part 2 and Part 3) ----
enum Cmd : uint8_t { CMD_PUMP_OFF, CMD_PUMP_ON, CMD_STATUS };

struct Msg {
  uint32_t id;          // unique message ID
  bool     urgent;      // urgent (alarm) or routine
  Cmd      cmd;
  int64_t  eventTimeUs; // when the sender generated the event (common board clock)
  int      level;
};

// =====================================================================
//  [PART 3 ZONE] Queues
//  Part 3 replaces linkQueue with urgentQueue + routineQueue.
// =====================================================================
QueueHandle_t urgentQueue;   // sender -> link, urgent messages
QueueHandle_t routineQueue;  // sender -> link, routine messages
SemaphoreHandle_t msgCount;  // counts messages waiting for the link
QueueHandle_t pumpQueue;   // link    -> receiver   [LOCKED]
volatile uint32_t nextMsgId = 1;

// Put each message in the right queue and wake the link
void sendToLink(const Msg &m) {
  QueueHandle_t q = m.urgent ? urgentQueue : routineQueue;
  if (xQueueSend(q, &m, 0) == pdTRUE) xSemaphoreGive(msgCount);
}

// [LOCKED] Common start: all periodic tasks are first released together at
// startTick + START_DELAY_MS, so the prediction's t = 0 case is reproducible.
#define START_DELAY_MS 10
TickType_t startTick = 0;

// [LOCKED] CPU load that uses real CPU TIME (vTaskDelay would BLOCK instead).
// It runs a fixed number of loop rounds, calibrated at startup, so if the task is
// preempted the work pauses and the job finishes later (unlike a clock-based wait).
volatile uint32_t burnSink = 0;
uint32_t itersPerMs = 1;

void burnCPU(uint32_t ms) {
  uint32_t n = ms * itersPerMs;
  for (uint32_t i = 0; i < n; i++) { burnSink += i; }
}

// Calibrate by timing burnCPU itself, then correcting, so burnCPU(30) really takes ~30 ms.
void calibrateBurn() {
  const uint32_t N = 200000;
  int64_t t0 = esp_timer_get_time();
  for (uint32_t i = 0; i < N; i++) { burnSink += i; }
  int64_t dt = esp_timer_get_time() - t0;          // first rough estimate
  itersPerMs = (uint32_t)((uint64_t)N * 1000 / dt);
  for (int k = 0; k < 3; k++) {                    // correct using burnCPU itself
    int64_t s = esp_timer_get_time();
    burnCPU(20);
    int64_t took = esp_timer_get_time() - s;       // µs for a 20 ms request
    itersPerMs = (uint32_t)((uint64_t)itersPerMs * 20000 / took);
  }
}

// [TEST SETTING helper] Measure execution time C of one job body, run alone
// (before the tasks start, so nothing can preempt it). Prints max and average.
#define C_SAMPLES 20
void measureC(const char *name, void (*job)()) {
  int64_t maxUs = 0, sumUs = 0;
  for (int i = 0; i < C_SAMPLES; i++) {
    int64_t t0 = esp_timer_get_time();
    job();
    int64_t c = esp_timer_get_time() - t0;
    if (c > maxUs) maxUs = c;
    sumUs += c;
  }
  Serial.printf("C_MEASURE,%s,max_ms=%.3f,avg_ms=%.3f,samples=%d\n",
                name, maxUs / 1000.0, (sumUs / C_SAMPLES) / 1000.0, C_SAMPLES);
}

// Job bodies used for measuring C (same work as inside each task)
QueueHandle_t measureQueue;
void sensorJob()    { int lv = analogRead(LEVEL_PIN); burnCPU(SENSOR_COMPUTE_MS); (void)lv; }
void telemetryJob() { burnCPU(TELEMETRY_COMPUTE_MS); Msg m = { 0, false, CMD_STATUS, esp_timer_get_time(), analogRead(LEVEL_PIN) };
                      xQueueSend(measureQueue, &m, 0); xQueueReceive(measureQueue, &m, 0); }
void analyticsJob() { burnCPU(ANALYTICS_COMPUTE_MS); }
void linkJob()      { Msg m = {}; xQueueSend(measureQueue, &m, 0); xQueueReceive(measureQueue, &m, 0);
                      xQueueSend(measureQueue, &m, 0); xQueueReceive(measureQueue, &m, 0); }  // receive + forward, CPU part only
void pumpJob()      { digitalWrite(PUMP_PIN, LOW); digitalWrite(PUMP_PIN, HIGH); (void)esp_timer_get_time(); }

// =====================================================================
//  [LOCKED] Periodic task: level sensor (sender, urgent messages)
//  Part 3 may change ONLY the marked xQueueSend line (which queue it sends to).
// =====================================================================
void sensorTask(void *pv) {
  TickType_t lastWake = startTick;
  vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(START_DELAY_MS));   // common first release (t = 0)
  bool pumpOn = true;
  for (;;) {
    int64_t sampleUs = esp_timer_get_time();    // event time = moment the level is sampled
    int level = analogRead(LEVEL_PIN);
    burnCPU(SENSOR_COMPUTE_MS);                 // filtering / processing
    if (pumpOn && level >= HIGH_THRESHOLD) {
      Msg m = { nextMsgId++, true, CMD_PUMP_OFF, sampleUs, level };
      sendToLink(m);                            // [PART 3 ZONE] -> urgentQueue
      pumpOn = false;
    } else if (!pumpOn && level <= LOW_THRESHOLD) {
      Msg m = { nextMsgId++, false, CMD_PUMP_ON, sampleUs, level };
      sendToLink(m);                            // [PART 3 ZONE] -> routineQueue
      pumpOn = true;
    }
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(SENSOR_PERIOD_MS));  // fixed period, no drift
  }
}

// =====================================================================
//  [LOCKED] Periodic task: telemetry (sender, routine messages)
//  Part 3 may change ONLY the marked xQueueSend line.
// =====================================================================
void telemetryTask(void *pv) {
  TickType_t lastWake = startTick;
  vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(START_DELAY_MS));   // common first release (t = 0)
  for (;;) {
    burnCPU(TELEMETRY_COMPUTE_MS);              // format status message
    Msg m = { nextMsgId++, false, CMD_STATUS, esp_timer_get_time(), analogRead(LEVEL_PIN) };
    if (TEST_MODE == PART2_RUN) sendToLink(m);  // [PART 3 ZONE] -> routineQueue (no STATUS traffic during Part 3 tests)
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(TELEMETRY_PERIOD_MS));
  }
}

// =====================================================================
//  [LOCKED] Periodic task: analytics (CPU load)
// =====================================================================
void analyticsTask(void *pv) {
  TickType_t lastWake = startTick;
  vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(START_DELAY_MS));   // common first release (t = 0)
  for (;;) {
    burnCPU(ANALYTICS_COMPUTE_MS);              // e.g. trend / filter calculation
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(ANALYTICS_PERIOD_MS));
  }
}

// =====================================================================
//  [PART 3 ZONE] Event-driven task: link
//  Now: simple FIFO from one queue. Part 3 adds FIFO / URGENT_FIRST selection
//  across urgentQueue + routineQueue. Keep: one transmission at a time,
//  LINK_TX_MS delay, forward to pumpQueue.
// =====================================================================
// Choose the next message according to POLICY
bool pickNext(Msg &out) {
  Msg u, r;
  bool hasU = xQueuePeek(urgentQueue,  &u, 0) == pdTRUE;
  bool hasR = xQueuePeek(routineQueue, &r, 0) == pdTRUE;
#if POLICY == URGENT_FIRST
  if (hasU) return xQueueReceive(urgentQueue,  &out, 0) == pdTRUE;
  if (hasR) return xQueueReceive(routineQueue, &out, 0) == pdTRUE;
#else  // FIFO
  if (hasU && (!hasR || u.id < r.id))
    return xQueueReceive(urgentQueue, &out, 0) == pdTRUE;
  if (hasR) return xQueueReceive(routineQueue, &out, 0) == pdTRUE;
#endif
  return false;
}

void linkTask(void *pv) {
  Msg m;
  for (;;) {
    xSemaphoreTake(msgCount, portMAX_DELAY);                 // blocks until a message is waiting
    if (pickNext(m)) {
      if (m.cmd != CMD_STATUS) {                             // log delivery order
        Serial.printf("SEL %lu %s t=%lld\n", (unsigned long)m.id,
                      m.urgent ? "URGENT" : "ROUTINE", esp_timer_get_time());
      }
      vTaskDelay(pdMS_TO_TICKS(LINK_TX_MS));                 // simulated transmission time
      xQueueSend(pumpQueue, &m, portMAX_DELAY);              // forward to receiver
    }
  }
}

// =====================================================================
//  [PART 3 ZONE] Test sender task (Part 3 adds this)
//  Sends the fixed workload, e.g. Workload A: R1 at 0 ms, R2 at 2 ms, U at 4 ms.
//  Runs only when TEST_MODE is a Part 3 workload. Create it in setup() with
//  priority PRIO_SENSOR.
// =====================================================================
struct TestStep { uint16_t offsetMs; bool urgent; };

#define TEST_REPEATS   10    // spec: workload repeated 10 times
#define REPEAT_GAP_MS  100   // spec: 100 ms apart

#if TEST_MODE == PART3_WORKLOAD_B
// spec Workload B: routine at 0, 1, 2, 3 ms, urgent at 5 ms
const TestStep TEST_SCRIPT[] = { {0, false}, {1, false}, {2, false}, {3, false}, {5, true} };
const char *WORKLOAD_NAME = "B";
#else
// spec Workload A: routine at 0, 2 ms, urgent at 4 ms
const TestStep TEST_SCRIPT[] = { {0, false}, {2, false}, {4, true} };
const char *WORKLOAD_NAME = "A";
#endif
const int TEST_LEN = sizeof(TEST_SCRIPT) / sizeof(TEST_SCRIPT[0]);
#define MAX_SENDS (TEST_REPEATS * 5)

void testSenderTask(void *pv) {
  Serial.printf("PART3_TEST workload=%s policy=%s tx=%d ms urgent_deadline=%d ms repeats=%d gap=%d ms\n",
                WORKLOAD_NAME, POLICY == FIFO ? "FIFO" : "URGENT_FIRST",
                LINK_TX_MS, URGENT_DEADLINE_MS, TEST_REPEATS, REPEAT_GAP_MS);

  static uint32_t ids[MAX_SENDS];
  static int64_t  eventUs[MAX_SENDS];
  static uint8_t  repOf[MAX_SENDS];
  static bool     urgOf[MAX_SENDS];
  int n = 0;

  TickType_t lastWake = startTick;
  vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(TEST_START_MS));   // test t = 0
  int64_t t0Us = esp_timer_get_time();
  uint32_t prevMs = 0;

  for (int rep = 0; rep < TEST_REPEATS; rep++) {
    for (int i = 0; i < TEST_LEN; i++) {
      uint32_t targetMs = rep * REPEAT_GAP_MS + TEST_SCRIPT[i].offsetMs;
      uint32_t gap = targetMs - prevMs;
      if (gap > 0) vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(gap));   // fixed release times
      prevMs = targetMs;

      bool urg = TEST_SCRIPT[i].urgent;
      Msg m = { nextMsgId++, urg, urg ? CMD_PUMP_OFF : CMD_PUMP_ON,
                esp_timer_get_time(), 0 };          // event time = generation time
      ids[n] = m.id; eventUs[n] = m.eventTimeUs; repOf[n] = rep; urgOf[n] = urg; n++;
      sendToLink(m);
    }
  }

  // Print after the test so Serial output cannot delay the scripted releases
  vTaskDelay(pdMS_TO_TICKS(REPEAT_GAP_MS));
  for (int k = 0; k < n; k++) {
    Serial.printf("SEND %lu %s rep=%d event=%lld offset=%.3f ms\n", (unsigned long)ids[k],
                  urgOf[k] ? "URGENT" : "ROUTINE", repOf[k], eventUs[k],
                  (eventUs[k] - t0Us) / 1000.0 - repOf[k] * REPEAT_GAP_MS);
  }
  Serial.println("TEST_END");
  vTaskDelete(NULL);
}

// =====================================================================
//  [LOCKED] Event-driven task: pump control (receiver)
// =====================================================================
void pumpTask(void *pv) {
  Msg m;
  for (;;) {
    if (xQueueReceive(pumpQueue, &m, portMAX_DELAY) == pdTRUE) {
      if (m.cmd == CMD_PUMP_OFF)      digitalWrite(PUMP_PIN, LOW);
      else if (m.cmd == CMD_PUMP_ON)  digitalWrite(PUMP_PIN, HIGH);
      int64_t done = esp_timer_get_time();
      // Temporary print. Will be replaced by buffered logging.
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

  calibrateBurn();
  Serial.printf("Calibrated: %lu loop rounds per ms\n", (unsigned long)itersPerMs);

  // Measure C of each job body, run alone, before the tasks start
  if (MEASURE_C_AT_START) {
    measureQueue = xQueueCreate(2, sizeof(Msg));
    measureC("PumpCtrl",  pumpJob);
    measureC("Link",      linkJob);
    measureC("Sensor",    sensorJob);
    measureC("Telemetry", telemetryJob);
    measureC("Analytics", analyticsJob);
    digitalWrite(PUMP_PIN, HIGH);   // pump back ON after the measurement
  }

  // [PART 3 ZONE] queue creation (Part 3: create urgentQueue + routineQueue here)
  urgentQueue  = xQueueCreate(16, sizeof(Msg));
  routineQueue = xQueueCreate(16, sizeof(Msg));
  msgCount     = xSemaphoreCreateCounting(32, 0);   // 16 + 16 slots
  pumpQueue = xQueueCreate(16, sizeof(Msg));   // [LOCKED]

  // [LOCKED] task creation (startTick taken just before, see START_DELAY_MS)
  startTick = xTaskGetTickCount();
  //          function       name         stack  param  priority        handle
  xTaskCreate(pumpTask,      "PumpCtrl",  4096,  NULL,  PRIO_PUMP,      NULL);
  xTaskCreate(linkTask,      "Link",      4096,  NULL,  PRIO_LINK,      NULL);
  xTaskCreate(sensorTask,    "Sensor",    4096,  NULL,  PRIO_SENSOR,    NULL);
  xTaskCreate(telemetryTask, "Telemetry", 4096,  NULL,  PRIO_TELEMETRY, NULL);
  xTaskCreate(analyticsTask, "Analytics", 4096,  NULL,  PRIO_ANALYTICS, NULL);
  // [PART 3 ZONE] scripted Part 3 workload (not created in Part 2 runs)
  if (TEST_MODE != PART2_RUN)
    xTaskCreate(testSenderTask, "TestSender", 4096, NULL, PRIO_SENSOR, NULL);

  Serial.printf("Started. Tick rate = %d Hz (1 tick = %d ms)\n",
                configTICK_RATE_HZ, 1000 / configTICK_RATE_HZ);
}

void loop() {
  vTaskDelete(NULL);   // remove Arduino's loop task so it doesn't compete for the CPU
}
