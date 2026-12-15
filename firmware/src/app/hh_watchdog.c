/*hh_watchdog.c*/

#include "FreeRTOS.h"
#include "task.h"
#include "hh_platform.h"//provides: hh_print, hh_print_u32, hh_println
#include "hh_watchdog.h"

#define SUPERVISOR_PRIORITY 4u

/*--------------------------------------------------------------------------------------------*/
typedef struct {
    uint8_t                  in_use;      /* field_1: 1 = a task registered this channel */
    uint32_t                 timeout_ms;  /* field_2: how long a channel may go without a kick */
    TickType_t               last_kick;   /* field_3: tick count at the most recent kick */
    Watchdog_ChannelStatus_t status;      /* field_4: UNUSED, OK, or TIMED_OUT */
    const char *name;                     /* label printed when this channel times out */
    Watchdog_TimeoutCb_t on_timeout;      /* function to call on timeout; NULL means the default action */
} WatchdogChannel_t;

/* Table where the watchdog stores what it knows about each channel.
 * It must stay above every function that uses it, because C reads a file top to bottom. */
static WatchdogChannel_t s_channels[WATCHDOG_MAX_CHANNELS];
/*--------------------------------------------------------------------------------------------*/
/* Watchdog_Register*/
/* A task calls this once and receives its handle (the channel number),
 * or WATCHDOG_INVALID_HANDLE when registration fails. */
WatchdogHandle_t Watchdog_Register(const Watchdog_ChannelConfig_t *config)
{
    if (config == NULL) {/*no config was given: check first, because reading through NULL crashes */
        return WATCHDOG_INVALID_HANDLE;
    }
    if (config->timeout_ms < WATCHDOG_MIN_TIMEOUT_MS ||/*timeout too small*/
        config->timeout_ms > WATCHDOG_MAX_TIMEOUT_MS) {/*timeout too large*/
        return WATCHDOG_INVALID_HANDLE;
    }

    for (uint32_t index = 0u; index < WATCHDOG_MAX_CHANNELS; index++) {
        taskENTER_CRITICAL();/*no other task may interrupt: checking the row and claiming it happen together*/
        if (s_channels[index].in_use == 0u) {
            s_channels[index].in_use     = 1u;
            s_channels[index].timeout_ms = config->timeout_ms;/*copy the timeout from the caller's config*/
            s_channels[index].name       = config->name;/*.h: 'Register' copies what it needs, b/c the config may live on the caller's stack*/
            s_channels[index].on_timeout = config->on_timeout;/*NULL means the default system action*/
            s_channels[index].last_kick  = xTaskGetTickCount();/*counts as a first kick*/
            s_channels[index].status     = WATCHDOG_CH_OK;
            taskEXIT_CRITICAL();
            return (WatchdogHandle_t)index;/*the channel number is the handle*/
        }
        taskEXIT_CRITICAL();/*this row was taken: leave the critical section, try the next row*/
    }
    return WATCHDOG_INVALID_HANDLE;/*no free channel*/
}
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_Kick*/
/*Signature in .h: void Watchdog_Kick(WatchdogHandle_t handle) */
void Watchdog_Kick(WatchdogHandle_t handle)
{
    if (handle >= WATCHDOG_MAX_CHANNELS || s_channels[handle].in_use == 0u) {
        return;/*.h: invalid or deregistered handle is ignored*/
    }
    taskENTER_CRITICAL();
    s_channels[handle].last_kick = xTaskGetTickCount();/*write down when the kick happened*/
    taskEXIT_CRITICAL();
}
/*--------------------------------------------------------------------------------------------*/
/*Signature in .h: Watchdog_ChannelStatus_t Watchdog_GetChannelStatus(WatchdogHandle_t handle) */
Watchdog_ChannelStatus_t Watchdog_GetChannelStatus(WatchdogHandle_t handle)/*WatchdogHandle_t is uint8_t -> WatchdogHandle_t can be as large as 255*/
{
    if (handle >= WATCHDOG_MAX_CHANNELS || s_channels[handle].in_use == 0u) {
        return WATCHDOG_CH_UNUSED;/*not registered, or a bad handle*/
    }
    return s_channels[handle].status;
}
		/*Health of one channel, as reported by Watchdog_GetChannelStatus().
		from hh_watchdog.h:
		typedef enum {				//enum: one value, chosen from a list of names, unlike a 'struct' that's like a form w/several blanks
			WATCHDOG_CH_UNUSED = 0, //not registered (or deregistered / bad handle)
			WATCHDOG_CH_OK,         // kicking on time
			WATCHDOG_CH_TIMED_OUT   //missed its timeout_ms
		} Watchdog_ChannelStatus_t;*/
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_Deregister*/
/*Frees a channel row so supervisor stops monitoring it and the handle can be registered again*/
/*Signature from .h: void Watchdog_Kick(WatchdogHandle_t handle);*/
void Watchdog_Deregister(WatchdogHandle_t handle)
{
	if (handle >= WATCHDOG_MAX_CHANNELS || s_channels[handle].in_use == 0u) {
		return;/*.h: invalid or deregistered handle is ignored*/
	}
	taskENTER_CRITICAL();
	s_channels[handle].in_use = 0u;
	s_channels[handle].status = WATCHDOG_CH_UNUSED;
	s_channels[handle].timeout_ms = 0u;
	s_channels[handle].last_kick = 0u;
	taskEXIT_CRITICAL();
}
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_SupervisorTask*/
/*Wakes every 100ms(WATCHDOG_CHECK_ERIOD_MS 100u in hh_watchdog.h) and checks if any registered channel has gone too long w/out a kick*/
static void Watchdog_SupervisorTask(void *pv)
{
    (void)pv;
    for (;;) {
        for (uint32_t index = 0u; index < WATCHDOG_MAX_CHANNELS; index++) {/*WATCHDOG_MAX_CHANNELS: 10u*/
            if (s_channels[index].in_use != 0u) {/*registered channel follow-on actions*/
            	TickType_t last_kick = s_channels[index].last_kick;/*read the kick time first*/
            	TickType_t now = xTaskGetTickCount();/*then read the clock, so now is never older than last_kick*/
                TickType_t gap = now - last_kick;/*unsigned subtraction stays correct across a wrap*/

                if (gap > pdMS_TO_TICKS(s_channels[index].timeout_ms) &&/*logical AND: both statements must be true*/
                    s_channels[index].status != WATCHDOG_CH_TIMED_OUT) {/*is status not equal to 2?*/
                														/*report each timeout once*/
                							/*.h: 2 = WATCHDOG_CH_TIMED_OUT*/
                    s_channels[index].status = WATCHDOG_CH_TIMED_OUT;
                    hh_print("[HH] watchdog TIMEOUT ch=");
                    hh_print_u32(index);
                    hh_print(" at tick=");
                    hh_print_u32((uint32_t)now);
                    hh_println("");
                    if (s_channels[index].on_timeout != NULL) {   /* the header: optional per-channel callback, runs in this supervisor task, so keep it short */
                        s_channels[index].on_timeout((WatchdogHandle_t)index, s_channels[index].name);
                    } else {
                        /*stop refreshing the IWDG. Added w/Watchdog_Start. */
                    }
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(WATCHDOG_CHECK_PERIOD_MS));/*sleep until the next check*/
    }
}
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_Init*/
/*Asks FreeRTOS to create supervisor task; returns true only if FreeRTOS succeeded*/
/*Nothing checks a channel until Init has run*/
bool Watchdog_Init(void)
{
    BaseType_t created = xTaskCreate(Watchdog_SupervisorTask, "watchdog",
                                     configMINIMAL_STACK_SIZE * 2U, NULL,
                                     SUPERVISOR_PRIORITY, NULL);
    return (created == pdPASS);/*true only if FreeRTOS created the supervisor task*/
}
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_IsHealthy*/
/*Signature from .h: bool Watchdog_IsHealthy(void);*/
/*Returns false as soon as one registered channel is not OK; empty rows are skipped*/
bool Watchdog_IsHealthy(void)
{
    for (uint32_t index = 0u; index < WATCHDOG_MAX_CHANNELS; index++) {
        if (s_channels[index].in_use != 0u &&/*only registered channels count*/
            s_channels[index].status != WATCHDOG_CH_OK) {/*a TIMED_OUT channel makes the whole system unhealthy*/
            return false;
        }
    }
    return true;/*every registered channel is OK (also true when no channel is registered)*/
}
