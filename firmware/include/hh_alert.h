/* JAL Alert */
#ifndef ALERT_H
#define ALERT_H

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    ALERT_NONE,
    ALERT_LOW,
    ALERT_HIGH,
    ALERT_CRITICAL_LOW,
    ALERT_CRITICAL_HIGH
} AlertLevel_t;

typedef struct {
    float temp_c;
    AlertLevel_t tempAlert;

    float spo2_pct;
    AlertLevel_t spo2Alert;

    uint16_t hr_bpm;
    AlertLevel_t hrAlert;
} AlertStatus_t;

typedef struct {
    float temp_critical_low;
    float temp_low;
    float temp_high;
    float temp_critical_high;

    float spo2_critical_low;
    float spo2_low;

    float hr_critical_low;
    float hr_low;
    float hr_high;
    float hr_critical_high;
} AlertThresholds_t;

/* Call these from tasks, not interrupt handlers. */
bool Alert_GetThresholds(AlertThresholds_t *out);
bool Alert_SetThresholds(const AlertThresholds_t *settings);

void AlertTask(void *pv);

#endif