#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "hh_alert.h"
#include "hh_platform.h"
#include "hh_filter.h"

/* Demo defaults loaded automatically on every boot.
 * COMMAND/CONFIG can update these through Alert_SetThresholds().
 */
static AlertThresholds_t thresholds = {
    .temp_critical_low  = 35.0f,
    .temp_low           = 36.0f,
    .temp_high          = 38.0f,
    .temp_critical_high = 39.5f,

    .spo2_critical_low = 90.0f,
    .spo2_low          = 95.0f,

    .hr_critical_low  = 40.0f,
    .hr_low           = 60.0f,
    .hr_high          = 101.0f,
    .hr_critical_high = 140.0f
};

bool Alert_GetThresholds(AlertThresholds_t *out)
{
    if (out == NULL) {
        return false;
    }

    /* Read one complete set of settings. */
    taskENTER_CRITICAL();
    *out = thresholds;
    taskEXIT_CRITICAL();

    return true;
}

bool Alert_SetThresholds(const AlertThresholds_t *settings)
{
    if (settings == NULL) {
        return false;
    }

    AlertThresholds_t next = *settings;

    /* Reject unordered limits and limits outside Filter's ranges.
     * These comparisons also reject NaN and infinity.
     */
    bool valid =
        next.temp_critical_low >= FILTER_TEMP_MIN_C &&
        next.temp_critical_low < next.temp_low &&
        next.temp_low < next.temp_high &&
        next.temp_high < next.temp_critical_high &&
        next.temp_critical_high <= FILTER_TEMP_MAX_C &&

        next.spo2_critical_low >= FILTER_SPO2_MIN_PCT &&
        next.spo2_critical_low < next.spo2_low &&
        next.spo2_low <= FILTER_SPO2_MAX_PCT &&

        next.hr_critical_low >= FILTER_HR_MIN_BPM &&
        next.hr_critical_low < next.hr_low &&
        next.hr_low < next.hr_high &&
        next.hr_high < next.hr_critical_high &&
        next.hr_critical_high <= FILTER_HR_MAX_BPM;

    if (!valid) {
        return false;
    }

    /* Replace all settings together. */
    taskENTER_CRITICAL();
    thresholds = next;
    taskEXIT_CRITICAL();

    return true;
}

static AlertLevel_t range_level(float value,
                                float critical_low,
                                float low,
                                float high,
                                float critical_high)
{
    if (value < critical_low) {
        return ALERT_CRITICAL_LOW;
    }

    if (value < low) {
        return ALERT_LOW;
    }

    if (value >= critical_high) {
        return ALERT_CRITICAL_HIGH;
    }

    if (value >= high) {
        return ALERT_HIGH;
    }

    return ALERT_NONE;
}

static const char *level_name(AlertLevel_t level)
{
    switch (level) {
        case ALERT_NONE:          return "NONE";
        case ALERT_LOW:           return "LOW";
        case ALERT_HIGH:          return "HIGH";
        case ALERT_CRITICAL_LOW:  return "CRITICAL_LOW";
        case ALERT_CRITICAL_HIGH: return "CRITICAL_HIGH";
        default:                  return "UNKNOWN";
    }
}

static void print_decimal(float value)
{
    uint32_t tenths = (uint32_t)(value * 10.0f + 0.5f);

    hh_print_u32(tenths / 10);
    hh_print(".");
    hh_print_u32(tenths % 10);
}

void AlertTask(void *pv)
{
    QueueHandle_t output = (QueueHandle_t)pv;
    FilteredSample_t sample;
    AlertThresholds_t limits;

    if (filteredQueue == NULL || output == NULL) {
        hh_println("[ALERT] missing input or output queue");
        vTaskDelete(NULL);
        return;
    }

    for (;;) {
        /* Wait up to 250 ms for a reading from Filter. */
        if (xQueueReceive(filteredQueue, &sample,
                          pdMS_TO_TICKS(250)) != pdPASS) {
            continue;
        }

        /* Use the same settings snapshot for all three vitals. */
        Alert_GetThresholds(&limits);

        AlertStatus_t status;

        status.temp_c = sample.ftemp_c;
        status.tempAlert = range_level(
            sample.ftemp_c,
            limits.temp_critical_low,
            limits.temp_low,
            limits.temp_high,
            limits.temp_critical_high
        );

        status.spo2_pct = sample.fspo2_pct;

        if (sample.fspo2_pct < limits.spo2_critical_low) {
            status.spo2Alert = ALERT_CRITICAL_LOW;
        } else if (sample.fspo2_pct < limits.spo2_low) {
            status.spo2Alert = ALERT_LOW;
        } else {
            status.spo2Alert = ALERT_NONE;
        }

        status.hr_bpm = (uint16_t)sample.fhr_bpm;
        status.hrAlert = range_level(
            sample.fhr_bpm,
            limits.hr_critical_low,
            limits.hr_low,
            limits.hr_high,
            limits.hr_critical_high
        );

        /* Keep the latest status available for Display. */
        if (xQueueOverwrite(output, &status) == pdPASS) {
            hh_print("[ALERT] seq=");
            hh_print_u32(sample.seq);

            hh_print(" t_ms=");
            hh_print_u32(sample.t_ms);

            hh_print(" temp=");
            print_decimal(status.temp_c);
            hh_print(" C ");
            hh_print(level_name(status.tempAlert));

            hh_print(" | spo2=");
            print_decimal(status.spo2_pct);
            hh_print("% ");
            hh_print(level_name(status.spo2Alert));

            hh_print(" | hr=");
            hh_print_u32(status.hr_bpm);
            hh_print(" bpm ");
            hh_print(level_name(status.hrAlert));

            hh_println("");
        } else {
            hh_println("[ALERT] queue write failed");
        }
    }
}