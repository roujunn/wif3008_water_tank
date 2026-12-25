// =====================================================================
//  WIF3008 Water Tank Control - main sketch
//  Board: ESP32-C3 DevKitM-1 (Wokwi). Slide potentiometer on GPIO1, LED (pump) on GPIO6.
//
//  HOW TO READ THE MARKERS IN THIS FILE
//    [TEST SETTING]  -> values you may change between test runs (record them in the report)
//    [PART 3 ZONE]   -> Part 3 may edit this section (queues, link, test sender)
//    [LOCKED]        -> do NOT change without telling the whole group
//    [MEASUREMENT]   -> Part 2 timing instrumentation (buffered trace + summary)
// =====================================================================

#include <Arduino.h>

// =====================================================================
//  [TEST SETTING] Change ONLY these values between runs.
// =====================================================================

// ---- Part 2.3: normal vs stress (change ONE value only: SENSOR_COMPUTE_MS) ----
//   Normal test : SENSOR_COMPUTE_MS = 1
//   Stress test : SENSOR_COMPUTE_MS = 17
//   Everything else below stays the same in both runs.
#define SENSOR_COMPUTE_MS     1     // normal = 1 ms, stress = 17 ms
#define TELEMETRY_COMPUTE_MS  2     // keep fixed
#define ANALYTICS_COMPUTE_MS  30    // keep fixed

// ---- Run control (keep fixed for both tests) ----
#define RUN_DURATION_MS       30000 // jobs/messages RELEASED in [0, 30000) ms are measured
#define SETTLE_MS             250   // wait after the window (> largest deadline, 200 ms) before
                                    // printing, so every measured job's deadline has passed
#define SCRIPTED_LEVEL        1     // 1 = deterministic level script (repeatable), 0 = slider
#define LEVEL_START           2000  // scripted level at sample 0
#define LEVEL_STEP            50    // +STEP per sample while the pump GPIO is ON, -STEP while OFF
#define DISABLE_IDLE_WDT      1     // 1 = take IDLE out of the task watchdog (needed: in the stress
                                    // test IDLE never runs). If this line fails to compile on your
                                    // core version, set 0 and note any "task_wdt" lines in the log.

// ---- Measuring execution time C (prints C_MEASURE lines at startup) ----
#define MEASURE_C_AT_START    1     // 1 = measure and print C before tasks start, 0 = skip

// ---- Part 3: message policy and workload (added by Part 3) ----
// #define POLICY      FIFO            // FIFO or URGENT_FIRST
// #define TEST_MODE   PART2_RUN       // PART2_RUN or PART3_WORKLOAD_A / PART3_WORKLOAD_B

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
#define PRIO_LOGGER     (configMAX_PRIORITIES - 1)  // [MEASUREMENT] only runs at t=0 and after the run

// ---- Periods / timing (ms) ----
#define SENSOR_PERIOD_MS     20
#define TELEMETRY_PERIOD_MS  100
#define ANALYTICS_PERIOD_MS  200
#define LINK_TX_MS           10    // fixed simulated transmission delay

// ---- Deadlines (ms), fixed before testing (Part 1.1). Same in normal and stress. ----
#define SENSOR_DEADLINE_MS     SENSOR_PERIOD_MS      // implicit deadline = period
#define TELEMETRY_DEADLINE_MS  TELEMETRY_PERIOD_MS
#define ANALYTICS_DEADLINE_MS  ANALYTICS_PERIOD_MS
#define PUMP_OFF_DEADLINE_MS   50                    // level sample -> GPIO6 LOW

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

// ---- [MEASUREMENT] trace record types ----
// Kept here, BEFORE the first function: the Arduino builder inserts automatic
// function prototypes just above the first function, so every type used in a
// function signature must already be defined at that point.
enum RecType : uint8_t { REC_JOB, REC_LINK, REC_MSG };
enum RecTask : uint8_t { T_SENSOR, T_TELEMETRY, T_ANALYTICS, T_LINK, T_PUMP };
const char *TASK_NAME[] = { "Sensor", "Telemetry", "Analytics", "Link", "PumpCtrl" };
const char *CMD_NAME[]  = { "PUMP_OFF", "PUMP_ON", "STATUS" };

struct Rec {
  uint8_t  type, task, cmd, urgent;
  uint32_t id;           // job number k (JOB) or message ID (LINK/MSG)
  int32_t  releaseUs;    // JOB: k*T. LINK/MSG: sender event time
  int32_t  startUs;      // task begins processing the job / takes the message
  int32_t  finishUs;     // required processing completes
};

// =====================================================================
//  [PART 3 ZONE] Queues
//  Part 3 replaces linkQueue with urgentQueue + routineQueue.
// =====================================================================
QueueHandle_t linkQueue;   // sender  -> link   (Part 3: split into urgent/routine)
QueueHandle_t pumpQueue;   // link    -> receiver   [LOCKED]
volatile uint32_t nextMsgId = 1;

// Two senders (Sensor P3, Telemetry P2) take IDs. "nextMsgId++" is read-modify-write,
// so it is done inside a critical section to keep every ID unique.
portMUX_TYPE idMux = portMUX_INITIALIZER_UNLOCKED;
uint32_t newMsgId() {
  portENTER_CRITICAL(&idMux);
  uint32_t id = nextMsgId++;
  portEXIT_CRITICAL(&idMux);
  return id;
}

// [LOCKED] Common start: all periodic tasks are first released together at
// startTick + START_DELAY_MS, so the prediction's t = 0 case is reproducible.
#define START_DELAY_MS 10
TickType_t startTick = 0;

// Actual pump output state (written by PumpCtrl). The scripted level follows it,
// so a late pump-off really makes the tank level overshoot.
volatile bool pumpGpioOn = true;

// =====================================================================
//  [MEASUREMENT] Buffered trace
//  Every job/message writes one record to RAM (a few µs, no Serial I/O).
//  All records are printed only after the run, by the logger task, while the
//  application tasks are suspended, so printing cannot change the timing.
//  All times are esp_timer_get_time() µs (one common board clock), stored
//  relative to t0 = the common first release (t = 0).
// =====================================================================
// (RecType, RecTask and Rec are defined above, next to Msg.)
#define MAX_RECORDS 3600
#define RUN_US ((int64_t)RUN_DURATION_MS * 1000)
Rec recs[MAX_RECORDS];
volatile uint32_t recCount = 0, recDropped = 0;
portMUX_TYPE recMux = portMUX_INITIALIZER_UNLOCKED;
volatile int64_t t0Us = 0;

// Messages generated inside the window (to count messages never delivered)
volatile uint32_t sentInWindow[3] = { 0, 0, 0 };   // indexed by Cmd
volatile int levelMax = LEVEL_START, levelMin = LEVEL_START;

void addRec(RecType type, RecTask task, uint32_t id, uint8_t cmd, bool urgent,
            int64_t releaseRelUs, int64_t startAbsUs, int64_t finishAbsUs) {
  if (releaseRelUs >= RUN_US) return;            // only releases inside the window are measured
  Rec r = { (uint8_t)type, (uint8_t)task, cmd, (uint8_t)urgent, id, (int32_t)releaseRelUs,
            (int32_t)(startAbsUs - t0Us), (int32_t)(finishAbsUs - t0Us) };
  portENTER_CRITICAL(&recMux);
  if (recCount < MAX_RECORDS) recs[recCount++] = r; else recDropped++;
  portEXIT_CRITICAL(&recMux);
}

void addJob(RecTask task, uint32_t k, uint32_t periodMs, int64_t startAbs, int64_t finishAbs) {
  addRec(REC_JOB, task, k, 0, false, (int64_t)k * periodMs * 1000, startAbs, finishAbs);
}

void addMsg(RecType type, RecTask task, const Msg &m, int64_t startAbs, int64_t finishAbs) {
  addRec(type, task, m.id, m.cmd, m.urgent, m.eventTimeUs - t0Us, startAbs, finishAbs);
}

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
  int scripted = LEVEL_START;
  for (uint32_t k = 0; ; k++) {                 // k = job ID, released at k * 20 ms
    int64_t sampleUs = esp_timer_get_time();    // start = event time = moment the level is sampled
    int raw = analogRead(LEVEL_PIN);            // always read the ADC, so C is the same in both modes
    if (k > 0) scripted += pumpGpioOn ? LEVEL_STEP : -LEVEL_STEP;   // tank fills / drains
    int level = SCRIPTED_LEVEL ? scripted : raw;
    burnCPU(SENSOR_COMPUTE_MS);                 // filtering / processing
    if (sampleUs - t0Us < RUN_US) {
      if (level > levelMax) levelMax = level;
      if (level < levelMin) levelMin = level;
    }
    if (pumpOn && level >= HIGH_THRESHOLD) {
      Msg m = { newMsgId(), true, CMD_PUMP_OFF, sampleUs, level };
      if (sampleUs - t0Us < RUN_US) sentInWindow[CMD_PUMP_OFF]++;
      xQueueSend(linkQueue, &m, 0);             // [PART 3 ZONE] -> urgentQueue
      pumpOn = false;
    } else if (!pumpOn && level <= LOW_THRESHOLD) {
      Msg m = { newMsgId(), false, CMD_PUMP_ON, sampleUs, level };
      if (sampleUs - t0Us < RUN_US) sentInWindow[CMD_PUMP_ON]++;
      xQueueSend(linkQueue, &m, 0);             // [PART 3 ZONE] -> routineQueue
      pumpOn = true;
    }
    addJob(T_SENSOR, k, SENSOR_PERIOD_MS, sampleUs, esp_timer_get_time());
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
  for (uint32_t k = 0; ; k++) {
    int64_t startUs = esp_timer_get_time();
    burnCPU(TELEMETRY_COMPUTE_MS);              // format status message
    Msg m = { newMsgId(), false, CMD_STATUS, esp_timer_get_time(), analogRead(LEVEL_PIN) };
    if (m.eventTimeUs - t0Us < RUN_US) sentInWindow[CMD_STATUS]++;
    xQueueSend(linkQueue, &m, 0);               // [PART 3 ZONE] -> routineQueue
    addJob(T_TELEMETRY, k, TELEMETRY_PERIOD_MS, startUs, esp_timer_get_time());
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(TELEMETRY_PERIOD_MS));
  }
}

// =====================================================================
//  [LOCKED] Periodic task: analytics (CPU load)
// =====================================================================
void analyticsTask(void *pv) {
  TickType_t lastWake = startTick;
  vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(START_DELAY_MS));   // common first release (t = 0)
  for (uint32_t k = 0; ; k++) {
    int64_t startUs = esp_timer_get_time();
    burnCPU(ANALYTICS_COMPUTE_MS);              // e.g. trend / filter calculation
    addJob(T_ANALYTICS, k, ANALYTICS_PERIOD_MS, startUs, esp_timer_get_time());
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(ANALYTICS_PERIOD_MS));
  }
}

// =====================================================================
//  [PART 3 ZONE] Event-driven task: link
//  Now: simple FIFO from one queue. Part 3 adds FIFO / URGENT_FIRST selection
//  across urgentQueue + routineQueue. Keep: one transmission at a time,
//  LINK_TX_MS delay, forward to pumpQueue.
// =====================================================================
void linkTask(void *pv) {
  Msg m;
  for (;;) {
    if (xQueueReceive(linkQueue, &m, portMAX_DELAY) == pdTRUE) {  // blocks until a message arrives
      int64_t takenUs = esp_timer_get_time();
      vTaskDelay(pdMS_TO_TICKS(LINK_TX_MS));                       // simulated transmission time
      addMsg(REC_LINK, T_LINK, m, takenUs, esp_timer_get_time());
      xQueueSend(pumpQueue, &m, portMAX_DELAY);                    // forward to receiver
    }
  }
}

// =====================================================================
//  [PART 3 ZONE] Test sender task (Part 3 adds this)
//  Sends the fixed workload, e.g. Workload A: R1 at 0 ms, R2 at 2 ms, U at 4 ms.
//  Runs only when TEST_MODE is a Part 3 workload. Create it in setup() with
//  priority PRIO_SENSOR.
// =====================================================================
// void testSenderTask(void *pv) { ... }

// =====================================================================
//  [LOCKED] Event-driven task: pump control (receiver)
// =====================================================================
void pumpTask(void *pv) {
  Msg m;
  for (;;) {
    if (xQueueReceive(pumpQueue, &m, portMAX_DELAY) == pdTRUE) {
      int64_t gotUs = esp_timer_get_time();
      if (m.cmd == CMD_PUMP_OFF)      { digitalWrite(PUMP_PIN, LOW);  pumpGpioOn = false; }
      else if (m.cmd == CMD_PUMP_ON)  { digitalWrite(PUMP_PIN, HIGH); pumpGpioOn = true;  }
      int64_t done = esp_timer_get_time();   // completion of the required action
      addMsg(REC_MSG, T_PUMP, m, gotUs, done);
    }
  }
}

// =====================================================================
//  [MEASUREMENT] Logger task (highest priority, but blocked during the run)
//   1. At the common release tick it records t0 (before any app task runs).
//   2. It sleeps for the whole run + SETTLE_MS.
//   3. It suspends the app tasks, prints every record and a per-task summary.
// =====================================================================
TaskHandle_t hPump, hLink, hSensor, hTelemetry, hAnalytics;

void printRec(const Rec &r) {
  const char *type = r.type == REC_JOB ? "JOB" : (r.type == REC_LINK ? "LINK" : "MSG");
  float dl = 0.0f;
  int met = -1;                                   // -1 = no deadline for this record
  if (r.type == REC_JOB) {
    dl = r.task == T_SENSOR ? SENSOR_DEADLINE_MS
       : r.task == T_TELEMETRY ? TELEMETRY_DEADLINE_MS : ANALYTICS_DEADLINE_MS;
  } else if (r.type == REC_MSG && r.cmd == CMD_PUMP_OFF) {
    dl = PUMP_OFF_DEADLINE_MS;
  }
  int32_t resp = r.finishUs - r.releaseUs;
  if (dl > 0) met = (resp <= (int32_t)(dl * 1000)) ? 1 : 0;
  Serial.printf("%s,%s,%lu,%s,%d,%.3f,%.3f,%.3f,%.1f,%.3f,%.3f,%d\n",
                type, TASK_NAME[r.task], (unsigned long)r.id,
                r.type == REC_JOB ? "-" : CMD_NAME[r.cmd], r.urgent,
                r.releaseUs / 1000.0, r.startUs / 1000.0, r.finishUs / 1000.0, dl,
                (r.startUs - r.releaseUs) / 1000.0, resp / 1000.0, met);
}

void summarisePeriodic(RecTask task, uint32_t periodMs, uint32_t deadlineMs) {
  uint32_t released = (RUN_DURATION_MS + periodMs - 1) / periodMs;   // releases k*T < RUN
  uint32_t completed = 0, late = 0;
  int32_t maxResp = 0, maxDelay = INT32_MIN;
  for (uint32_t i = 0; i < recCount; i++) {
    const Rec &r = recs[i];
    if (r.type != REC_JOB || r.task != task) continue;
    completed++;
    int32_t resp = r.finishUs - r.releaseUs;
    if (resp > maxResp) maxResp = resp;
    if (r.startUs - r.releaseUs > maxDelay) maxDelay = r.startUs - r.releaseUs;
    if (resp > (int32_t)deadlineMs * 1000) late++;
  }
  uint32_t unfinished = released - completed;   // still unfinished, deadline already passed
  // Jobs of one task finish in order, so the unfinished ones are k = completed .. released-1
  for (uint32_t k = completed; k < released; k++) {
    Serial.printf("UNFINISHED,%s,%lu,-,0,%.3f,-,-,%.1f,-,-,0\n", TASK_NAME[task],
                  (unsigned long)k, (double)k * periodMs, (float)deadlineMs);
  }
  Serial.printf("SUMMARY,%s,released=%lu,completed=%lu,max_resp_ms=%.3f,max_start_delay_ms=%.3f,"
                "deadline_ms=%lu,late=%lu,unfinished=%lu,misses=%lu\n",
                TASK_NAME[task], (unsigned long)released, (unsigned long)completed,
                maxResp / 1000.0, completed ? maxDelay / 1000.0 : 0.0, (unsigned long)deadlineMs,
                (unsigned long)late, (unsigned long)unfinished, (unsigned long)(late + unfinished));
}

void summariseMsg(Cmd cmd, const char *name, uint32_t deadlineMs) {
  uint32_t delivered = 0, late = 0;
  int32_t maxResp = 0;
  for (uint32_t i = 0; i < recCount; i++) {
    const Rec &r = recs[i];
    if (r.type != REC_MSG || r.cmd != cmd) continue;
    delivered++;
    int32_t resp = r.finishUs - r.releaseUs;
    if (resp > maxResp) maxResp = resp;
    if (deadlineMs && resp > (int32_t)deadlineMs * 1000) late++;
  }
  uint32_t undelivered = sentInWindow[cmd] - delivered;
  if (deadlineMs) {
    Serial.printf("SUMMARY,%s,events=%lu,completed=%lu,max_resp_ms=%.3f,deadline_ms=%lu,"
                  "late=%lu,unfinished=%lu,misses=%lu\n", name,
                  (unsigned long)sentInWindow[cmd], (unsigned long)delivered, maxResp / 1000.0,
                  (unsigned long)deadlineMs, (unsigned long)late, (unsigned long)undelivered,
                  (unsigned long)(late + undelivered));
  } else {
    Serial.printf("SUMMARY,%s,events=%lu,completed=%lu,max_resp_ms=%.3f,deadline_ms=none\n",
                  name, (unsigned long)sentInWindow[cmd], (unsigned long)delivered, maxResp / 1000.0);
  }
}

void loggerTask(void *pv) {
  TickType_t lastWake = startTick;
  // Wake one tick early, then spin until the common release tick, so t0 is read
  // right after that tick interrupt and before any application task runs.
  vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(START_DELAY_MS) - 1);
  while (xTaskGetTickCount() - startTick < pdMS_TO_TICKS(START_DELAY_MS)) { }
  t0Us = esp_timer_get_time();

  vTaskDelayUntil(&lastWake, 1 + pdMS_TO_TICKS(RUN_DURATION_MS + SETTLE_MS));

  // Freeze the application so the long print cannot change any measured value
  vTaskSuspend(hAnalytics); vTaskSuspend(hTelemetry); vTaskSuspend(hSensor);
  vTaskSuspend(hLink);      vTaskSuspend(hPump);

  Serial.println("\n=== RUN FINISHED ===");
  Serial.printf("SETTINGS,SENSOR_COMPUTE_MS=%d,TELEMETRY_COMPUTE_MS=%d,ANALYTICS_COMPUTE_MS=%d,"
                "RUN_DURATION_MS=%d,SETTLE_MS=%d,SCRIPTED_LEVEL=%d,LEVEL_START=%d,LEVEL_STEP=%d,"
                "LINK_TX_MS=%d,DEADLINES_MS=S%d/T%d/A%d/OFF%d,IDLE_WDT_OFF=%d,TICK_HZ=%d,ITERS_PER_MS=%lu\n",
                SENSOR_COMPUTE_MS, TELEMETRY_COMPUTE_MS, ANALYTICS_COMPUTE_MS, RUN_DURATION_MS,
                SETTLE_MS, SCRIPTED_LEVEL, LEVEL_START, LEVEL_STEP, LINK_TX_MS,
                SENSOR_DEADLINE_MS, TELEMETRY_DEADLINE_MS, ANALYTICS_DEADLINE_MS, PUMP_OFF_DEADLINE_MS,
                DISABLE_IDLE_WDT, configTICK_RATE_HZ, (unsigned long)itersPerMs);
  Serial.printf("RECORDS,stored=%lu,dropped=%lu\n", (unsigned long)recCount, (unsigned long)recDropped);
  Serial.println("type,task,id,cmd,urgent,release_ms,start_ms,finish_ms,deadline_ms,start_delay_ms,resp_ms,met");
  for (uint32_t i = 0; i < recCount; i++) printRec(recs[i]);

  Serial.println("\n=== SUMMARY ===");
  summarisePeriodic(T_SENSOR,    SENSOR_PERIOD_MS,    SENSOR_DEADLINE_MS);
  summarisePeriodic(T_TELEMETRY, TELEMETRY_PERIOD_MS, TELEMETRY_DEADLINE_MS);
  summarisePeriodic(T_ANALYTICS, ANALYTICS_PERIOD_MS, ANALYTICS_DEADLINE_MS);
  summariseMsg(CMD_PUMP_OFF, "PumpOff", PUMP_OFF_DEADLINE_MS);
  summariseMsg(CMD_PUMP_ON,  "PumpOn",  0);
  summariseMsg(CMD_STATUS,   "Status",  0);
  Serial.printf("SUMMARY,Level,max=%d,min=%d,high_threshold=%d,low_threshold=%d\n",
                levelMax, levelMin, HIGH_THRESHOLD, LOW_THRESHOLD);
  Serial.println("=== END ===");
  vTaskDelete(NULL);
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

#if DISABLE_IDLE_WDT
  disableCore0WDT();   // the stress test keeps the CPU 100 % busy, so IDLE cannot feed the watchdog
#endif

  // [PART 3 ZONE] queue creation (Part 3: create urgentQueue + routineQueue here)
  linkQueue = xQueueCreate(16, sizeof(Msg));
  pumpQueue = xQueueCreate(16, sizeof(Msg));   // [LOCKED]

  // [LOCKED] task creation (startTick taken just before, see START_DELAY_MS)
  startTick = xTaskGetTickCount();
  //          function       name         stack  param  priority        handle
  xTaskCreate(pumpTask,      "PumpCtrl",  4096,  NULL,  PRIO_PUMP,      &hPump);
  xTaskCreate(linkTask,      "Link",      4096,  NULL,  PRIO_LINK,      &hLink);
  xTaskCreate(sensorTask,    "Sensor",    4096,  NULL,  PRIO_SENSOR,    &hSensor);
  xTaskCreate(telemetryTask, "Telemetry", 4096,  NULL,  PRIO_TELEMETRY, &hTelemetry);
  xTaskCreate(analyticsTask, "Analytics", 4096,  NULL,  PRIO_ANALYTICS, &hAnalytics);
  xTaskCreate(loggerTask,    "Logger",    4096,  NULL,  PRIO_LOGGER,    NULL);   // [MEASUREMENT]
  // [PART 3 ZONE] create testSenderTask here when TEST_MODE is a Part 3 workload

  Serial.printf("Started. Tick rate = %d Hz (1 tick = %d ms). Running %d ms, trace prints at the end...\n",
                configTICK_RATE_HZ, 1000 / configTICK_RATE_HZ, RUN_DURATION_MS);
}

void loop() {
  vTaskDelete(NULL);   // remove Arduino's loop task so it doesn't compete for the CPU
}
