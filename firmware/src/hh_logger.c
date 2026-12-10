#include <stdint.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "hh_logger.h"
#include "hh_platform.h"




/* Maximum number of stored telemetry records */
#define MAX_LOG_RECORDS 100

/* Memory storage for telemetry messages */
static TelemetryMessage_t logBuffer[MAX_LOG_RECORDS];

/* Tracks the next position and number of stored records */
static uint32_t logIndex = 0;
static uint32_t logCount = 0;


/* Store telemetry messages in a 100-record circular buffer */
static void StoreLog(const TelemetryMessage_t *message)
{
    /* Copy the incoming message into the next buffer position */
    logBuffer[logIndex] = *message;

    /* Move to the next position, wrapping at 100 */
    logIndex = (logIndex + 1) % MAX_LOG_RECORDS;

    /* Count records until buffer reaches capacity */
    if (logCount < MAX_LOG_RECORDS) {
        logCount++;
    }
}

/* Clear stored logging records */
void LoggerClear(void)
{
    logIndex = 0;
    logCount = 0;
}


/* Logger FreeRTOS task */
void LoggerTask(void *pv)
{
    QueueHandle_t inputQueue = (QueueHandle_t)pv;
    TelemetryMessage_t message;

    for (;;)
    {
        /* Wait for a message from Telemetry */
    	if (xQueueReceive(inputQueue, &message, portMAX_DELAY) == pdPASS)
        {
            /* Store the received message */
            StoreLog(&message);

            if (logCount == 1)
            {
                hh_println("[LOGGER] Verified stored message:");
                hh_println(logBuffer[0].text);
            }

            hh_print("[LOGGER] Stored record ");
            hh_print_u32(logCount);
            hh_println("/100");
        }
    }
}
