/* hh_display.c -- DISPLAY subsystem (Christian Sivongxay)
 *
 * Each loop:
 *   1) waits up to 250 ms for a judged reading (never forever),
 *   2) prints one display line on the UART (Flask page reads it),
 *   3) bumps its heartbeat.
 *
 * Where the readings come from:
 *   - REAL:  app_start passes ALERT's output queue as the task parameter,
 *            and DisplayTask reads AlertStatus_t from it.
 *   - STUB:  if the parameter is NULL (or DISPLAY_FORCE_STUB is 1), DisplayTask
 *            plays a slow, readable patient scenario instead (see script[]).
 *   - DEMO:  the web dashboard's switch sends one character down the UART:
 *            'D' plays the scenario, 'A' goes back to ALERT's queue. No reflash.
 *   display_post_alert() still works too: anything posted there is shown.
 */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "hh_platform.h"
#include "hh_display.h"

/* Set to 1 once the real watchdog provides Watchdog_Register/Watchdog_Kick */
#define DISPLAY_USE_WATCHDOG  0
#if DISPLAY_USE_WATCHDOG
#include "hh_watchdog.h"
#endif

/* Set to 1 to test with the stub scenario even when ALERT's queue is passed in.
 * Leave at 0 in anything you commit. */
#define DISPLAY_FORCE_STUB    0

/* Demo switch over the UART: 'D' = test scenario, 'A' = ALERT's queue.
 * Demo only: set to 0 once COMMAND reads USART3, so DISPLAY never takes its bytes. */
#define DISPLAY_DEMO_UART     1

/* The scenario plays this many times faster than written (1 = real time).
 * 3 makes one loop about 90 s: critical fever ~15 s in, lead-off ~77 s in. */
#define DISPLAY_STUB_SPEED    3

static QueueHandle_t displayQ = NULL;     /* for display_post_alert(), keep-latest */
static volatile uint32_t heartbeat = 0;

/* ======================================================================
 * STUB scenario: a patient whose vitals change slowly, like the real thing.
 * Each step glides from where the last one ended to its targets over `secs`.
 * One full loop takes about 4.5 minutes and hits every alert level.
 * ====================================================================== */
typedef struct {
    uint16_t    secs;          /* how long this step takes                 */
    float       temp, spo2;    /* where the vitals end up by the end       */
    uint16_t    hr;
    bool        sensor_off;    /* true = lead fell off: reads all zeros    */
    const char *label;         /* printed once when the step starts        */
} StubStep_t;

static const StubStep_t script[] = {
    { 10, 36.8f, 98.0f,  72, false, "normal" },
    { 20, 38.4f, 97.0f,  96, false, "fever building (HIGH)" },
    { 15, 39.6f, 96.0f, 136, false, "fever peaks (CRITICAL HIGH)" },
    { 10, 39.6f, 96.0f, 138, false, "fever holding" },
    { 20, 36.9f, 98.0f,  76, false, "fever breaks, back to normal" },
    { 20, 36.9f, 93.0f,  80, false, "SpO2 dropping (LOW)" },
    { 15, 36.9f, 88.0f,  92, false, "SpO2 critical (CRITICAL LOW)" },
    { 20, 36.8f, 98.0f,  74, false, "oxygen given, recovering" },
    { 15, 36.8f, 98.0f,  52, false, "heart rate slowing (LOW)" },
    { 10, 36.7f, 98.0f,  36, false, "bradycardia (CRITICAL LOW)" },
    { 15, 36.8f, 98.0f,  72, false, "heart rate recovers" },
    { 15, 35.6f, 98.0f,  66, false, "patient getting cold (LOW)" },
    { 10, 34.6f, 97.0f,  60, false, "hypothermia (CRITICAL LOW)" },
    { 20, 36.8f, 98.0f,  72, false, "warmed up, back to normal" },
    {  8, 36.8f,  0.0f,   0, true,  "pulse-ox lead fell off (temp still fine)" },
    {  5, 36.8f, 98.0f,  72, false, "lead reattached" },
};
#define SCRIPT_LEN (sizeof(script) / sizeof(script[0]))

/* Same limits the team slides use; only needed for the stub's own levels */
static AlertLevel_t level_temp(float t)
{
    if (t >= 39.0f) return ALERT_CRITICAL_HIGH;
    if (t >= 38.0f) return ALERT_HIGH;
    if (t <  35.0f) return ALERT_CRITICAL_LOW;
    if (t <  36.0f) return ALERT_LOW;
    return ALERT_NONE;
}
static AlertLevel_t level_spo2(float s)
{
    if (s <= 90.0f) return ALERT_CRITICAL_LOW;
    if (s <= 94.0f) return ALERT_LOW;
    return ALERT_NONE;
}
static AlertLevel_t level_hr(uint16_t h)
{
    if (h >= 130) return ALERT_CRITICAL_HIGH;
    if (h >= 110) return ALERT_HIGH;
    if (h <  40)  return ALERT_CRITICAL_LOW;
    if (h <  55)  return ALERT_LOW;
    return ALERT_NONE;
}

/* Tiny bit of noise so it looks like a real sensor (deterministic, no libc) */
static float jitter(uint32_t *seed, float amount)
{
    *seed = *seed * 1664525u + 1013904223u;
    float r = (float)((*seed >> 9) & 0xFFFFu) / 65535.0f;   /* 0..1 */
    return (r - 0.5f) * 2.0f * amount;
}

/* Produce the stub reading for this 250 ms tick */
static uint32_t step = 0, tick_in_step = 0, seed = 12345u;
static float temp = 36.8f, spo2 = 98.0f, hr = 72.0f;     /* current values */
static float from_t = 36.8f, from_s = 98.0f, from_h = 72.0f;

/* Start the scenario over from "normal" */
static void stub_restart(void)
{
    step = 0; tick_in_step = 0;
    from_t = 36.8f; from_s = 98.0f; from_h = 72.0f;
}

static void stub_next(AlertStatus_t *out)
{

    const StubStep_t *st = &script[step];
    uint32_t ticks = (uint32_t)st->secs * (1000u / DISPLAY_REFRESH_PERIOD_MS) / DISPLAY_STUB_SPEED;
    if (ticks == 0) ticks = 1;

    if (tick_in_step == 0) {
        hh_print("[DISPLAY] stub scenario: ");
        hh_println(st->label);
    }

    float f = (float)(tick_in_step + 1) / (float)ticks;   /* 0..1 through step */
    temp = from_t + (st->temp - from_t) * f;
    out->temp_c    = temp + jitter(&seed, 0.05f);
    out->tempAlert = level_temp(out->temp_c);

    if (st->sensor_off) {
        /* Pulse-ox lead off: SpO2 and HR read zero, temperature keeps working */
        out->spo2_pct = 0.0f; out->hr_bpm = 0;
        out->spo2Alert = out->hrAlert = ALERT_NONE;
    } else {
        spo2 = from_s + (st->spo2 - from_s) * f;
        hr   = from_h + ((float)st->hr - from_h) * f;

        out->spo2_pct = spo2 + jitter(&seed, 0.3f);
        if (out->spo2_pct > 100.0f) out->spo2_pct = 100.0f;
        out->hr_bpm   = (uint16_t)(hr + jitter(&seed, 1.5f) + 0.5f);

        out->spo2Alert = level_spo2(out->spo2_pct);
        out->hrAlert   = level_hr(out->hr_bpm);
    }

    if (++tick_in_step >= ticks) {           /* move to the next step */
        from_t = st->temp;
        if (!st->sensor_off) { from_s = st->spo2; from_h = (float)st->hr; }
        tick_in_step = 0;
        step = (step + 1) % SCRIPT_LEN;
    }
}

/* ---- services other subsystems call ---- */

/* Optional push path. Keep-latest, never blocks. */
bool display_post_alert(const AlertStatus_t *status)
{
    if (status == NULL || displayQ == NULL) return false;
    return xQueueOverwrite(displayQ, status) == pdPASS;
}

/* Goes up by 1 every loop. */
uint32_t display_get_heartbeat(void)
{
    return heartbeat;
}

/* ---- helpers ---- */

static const char *lvl(AlertLevel_t l)
{
    switch (l) {
        case ALERT_LOW:           return "LOW";
        case ALERT_HIGH:          return "HIGH";
        case ALERT_CRITICAL_LOW:  return "CRITICAL_LOW";
        case ALERT_CRITICAL_HIGH: return "CRITICAL_HIGH";
        default:                  return "NONE";
    }
}

static void print_float(float f)
{
    if (f < 0.0f) { hh_print("-"); f = -f; }
    hh_print_float1(f);
}

/* Values no real patient could have -> sensor problem, not a patient alarm */
static bool temp_ok(float t)  { return t >= 25.0f && t <= 45.0f; }
static bool spo2_ok(float s)  { return s > 0.0f  && s <= 100.0f; }
static bool hr_ok(uint16_t h) { return h > 0     && h <= 250; }

static void show(const AlertStatus_t *s)
{
    bool bad = !temp_ok(s->temp_c) || !spo2_ok(s->spo2_pct) || !hr_ok(s->hr_bpm);

    hh_print("[DISPLAY] temp=");
    print_float(s->temp_c);
    hh_print(" C ");
    hh_print(temp_ok(s->temp_c) ? lvl(s->tempAlert) : "BAD");

    hh_print(" | spo2=");
    print_float(s->spo2_pct);
    hh_print("% ");
    hh_print(spo2_ok(s->spo2_pct) ? lvl(s->spo2Alert) : "BAD");

    hh_print(" | hr=");
    hh_print_u32(s->hr_bpm);
    hh_print(" bpm ");
    hh_print(hr_ok(s->hr_bpm) ? lvl(s->hrAlert) : "BAD");

    hh_println(bad ? " | Outlier" : "");
}

/* ---- the task ---- */

void DisplayTask(void *pv)
{
    QueueHandle_t alertQ = DISPLAY_FORCE_STUB ? NULL : (QueueHandle_t)pv;
    bool demo = false;                     /* switched from the dashboard */
    AlertStatus_t in;
    uint32_t misses = 0;

    displayQ = xQueueCreate(1, sizeof(AlertStatus_t));
    if (displayQ == NULL) {
        hh_println("[DISPLAY] queue create failed");
    }

    hh_println(alertQ ? "[DISPLAY] mode: alert (ALERT queue)"
                      : "[DISPLAY] mode: demo (no ALERT queue given)");

#if DISPLAY_USE_WATCHDOG
    Watchdog_ChannelConfig_t cfg = { "DISPLAY", 500u, NULL };
    WatchdogHandle_t wd = Watchdog_Register(&cfg);
#endif

    for (;;) {
        bool got = false;

#if DISPLAY_DEMO_UART
        /* Mode switch from the dashboard: 'D' = demo, 'A' = ALERT data */
        while (hh_uart_rx_ready()) {
            char c = hh_uart_getc();
            if ((c == 'D' || c == 'd') && !demo) {
                demo = true;
                stub_restart();
                hh_println("[DISPLAY] mode: demo (test scenario)");
            } else if ((c == 'A' || c == 'a') && demo) {
                demo = false;
                hh_println("[DISPLAY] mode: alert (ALERT queue)");
            }
        }
#endif

        if (alertQ != NULL && !demo) {
            /* REAL: wait for ALERT's next judged reading, but never forever */
            got = (xQueueReceive(alertQ, &in,
                                 pdMS_TO_TICKS(DISPLAY_REFRESH_PERIOD_MS)) == pdPASS);
        } else {
            /* STUB: next step of the test scenario */
            AlertStatus_t fake;
            stub_next(&fake);
            display_post_alert(&fake);
            vTaskDelay(pdMS_TO_TICKS(DISPLAY_REFRESH_PERIOD_MS));
        }

        /* Anything pushed via display_post_alert() (newest only) */
        if (!got && displayQ != NULL) {
            got = (xQueueReceive(displayQ, &in, 0) == pdPASS);
        }

        if (got) {
            show(&in);
            misses = 0;
        } else if (++misses == 4) {          /* 4 x 250 ms = 1 s with nothing */
            hh_println("[DISPLAY] no data from ALERT for 1 s");
        }

        heartbeat++;
#if DISPLAY_USE_WATCHDOG
        Watchdog_Kick(wd);
#endif
    }
}