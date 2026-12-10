#include "FreeRTOS.h"
#include "task.h"
#include "hh_platform.h"
#include "hh_watchdog.h"

//blank form
typedef struct {
    uint8_t                  in_use; //field_1: 1= a task registered this channel
    uint32_t				 timeout_ms;//field_2: how long a channel may go w/out a kick
	TickType_t				 last_kick;//field_3: tick count @ most recent kick
	Watchdog_ChannelStatus_t status;//field_4: UNUSED, OK, or TIMED_OUT
} WatchdogChannel_t;

static WatchdogChannel_t s_channel[WATCHDOG_MAX_CHANNELS];//array;static channel table
