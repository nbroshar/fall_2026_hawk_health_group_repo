/*
 * Telemetry.h
 *
 *  Created on: Sep 23, 2026
 *      Author: coredwj
 */

#ifndef TELEMETRY_H
#define TELEMETRY_H

#include "hh_alert.h"
#include "FreeRTOS.h"
#include "queue.h"
/* Formatted Telemetry message for Display and Logger */
#define TELEMETRY_MESSAGE_SIZE 256

typedef struct {
    char text[TELEMETRY_MESSAGE_SIZE];
} TelemetryMessage_t;

typedef struct {
    uint32_t time_ms; //time to be logged for data
    AlertStatus_t alertStatus; //filter data and its alerts
} TelemetryData_t;

/* Formatted message for the Display subsystem */
#define TELEMETRY_MESSAGE_SIZE 256


/* Output Queues*/
typedef struct {
	QueueHandle_t alertQueue;
	QueueHandle_t displayQueue;
	QueueHandle_t loggerQueue;
} TelemetryQueues_t;

void TelemetryTask(void *pv); // task to take in data, and arrange it into a string for display and log

#endif /* TELEMETRY_H */
