/*hh_watchdog.c*/

#include "FreeRTOS.h"
#include "task.h"
#include "hh_platform.h"//provides: hh_print, hh_print_u32, hh_println
#include "hh_watchdog.h"

#define SUPERVISOR_PRIORITY 4u/*Used: by Watchdog_Init*/

/*RCC_CSR (Reset and Clock Control, Control/Status Register): Memory map in RM0410 section 5.3.21*/
#define RCC_CSR_REGISTER (*(volatile uint32_t *)0x40023874u)/*RCC base 0x40023800 + offset 0x74(RCC_CSR register)
															  volatile = the value can change by
															  itself, so read it fresh */
															 /*"treat the number 0x40023874 as the address of a
															  32-bit value, and read or write the value stored there."
															  That is how the code reaches the chip's reset flags*/
#define RCC_CSR_RMVF     (1u << 24)/*write 1: clear all the reset flags*/
#define RCC_CSR_BORRSTF  (1u << 25)/*BORRSTF (Brown-Out Reset Flag), bit 25*/
#define RCC_CSR_PINRSTF  (1u << 26)/*PINRSTF (Pin Reset Flag), bit 26: the reset button*/
#define RCC_CSR_PORRSTF  (1u << 27)/*PORRSTF (Power-On Reset Flag), bit 27*/
#define RCC_CSR_SFTRSTF  (1u << 28)/*SFTRSTF (Software Reset Flag), bit 28: firmware asked for it*/
#define RCC_CSR_IWDGRSTF (1u << 29)/*IWDGRSTF (Independent Watchdog Reset Flag), bit 29*/
#define RCC_CSR_WWDGRSTF (1u << 30)/*WWDGRSTF (Window Watchdog Reset Flag), bit 30*/
#define RCC_CSR_LPWRRSTF (1u << 31)/*LPWRRSTF (Low-Power Reset Flag), bit 31*/

static WatchdogResetReason_t s_reset_reason = WATCHDOG_RESET_UNKNOWN;/*static = private to this file.
																	   Holds: reason that Watchdog_Init finds.
																	   Starts: as UNKNOWN */
/*--------------------------------------------------------------------------------------------*/
typedef struct {
    uint8_t                  in_use;      /* field_1: 1 = a task registered this channel */
    uint32_t                 timeout_ms;  /* field_2: how long a channel may go without a kick */
    TickType_t               last_kick;   /* field_3: tick count at the most recent kick */
    Watchdog_ChannelStatus_t status;      /* field_4: UNUSED, OK, or TIMED_OUT */
    const char *name;                     /* label printed when this channel times out */
    Watchdog_TimeoutCb_t on_timeout;      /* function to call on timeout; NULL means the default action */
} WatchdogChannel_t;

/*Table where the watchdog stores what it knows about each channel.
 *It must stay above every function that uses it, because C reads a file top to bottom*/
static WatchdogChannel_t s_channels[WATCHDOG_MAX_CHANNELS];
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_Register*/
/*A task calls this once and receives its handle (the channel number),
 *or WATCHDOG_INVALID_HANDLE when registration fails*/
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
                    if (s_channels[index].on_timeout != NULL) {   /*the header: optional per-channel callback, runs in this supervisor task, so keep it short */
                        s_channels[index].on_timeout((WatchdogHandle_t)index, s_channels[index].name);
                    } else {
                        /*stop refreshing the IWDG. Added w/Watchdog_Start*/
                    }
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(WATCHDOG_CHECK_PERIOD_MS));/*sleep until the next check*/
    }
}
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_ReadResetReason*/
/*Helper: reads the chip's reset flags and picks one reasonr*/
/*Reset value: what the register RCC_CSR (0x0E000000; written in hex "base 16") holds right after the chip powers up*/
/*Reads the RCC_CSR flags and picks on reason. The specific causes are checked first, b/c a power-on reset also sets:
 * POR (Power-On Reset); chip lost power and came back (cold start),
 * BOR (Brown-Out Reset); supply voltage dipped too low for a moment so chip reset itself to stay safe, and
 * PIN (Reset from the NRST pin); someone pressed reset button
 * flags (
 * */
static WatchdogResetReason_t Watchdog_ReadResetReason(void)
{
    uint32_t flags = RCC_CSR_REGISTER;/*uint32_t: a 32-bit whole number;
    											   copies the register into a variable
    											   so the flags are saved before
    											   anything clears them */
            /*"&" keeps only one bit.*/
    if ((flags & RCC_CSR_IWDGRSTF) != 0u) { return WATCHDOG_RESET_IWDG; }/*Is the IWDG flag on?
    																							   Yes: the watchdog timer reset the chip */
    if ((flags & RCC_CSR_WWDGRSTF) != 0u) { return WATCHDOG_RESET_WWDG; }/*Is the window watchdog flag on?
    																	   Yes: the window watchdog reset the chip */

    if ((flags & RCC_CSR_LPWRRSTF) != 0u) { return WATCHDOG_RESET_LOW_POWER; }/*Is the low-power reset flag on?
    																		    Yes: a low-power mode reset the chip*/

    if ((flags & RCC_CSR_SFTRSTF)  != 0u) { return WATCHDOG_RESET_SOFTWARE; }/*Is the software reset flag on?
    																		Yes: the firmware asked for the reset*/

    if ((flags & RCC_CSR_PORRSTF)  != 0u) { return WATCHDOG_RESET_POWER_ON; }/*Is the power-on flag on? Checked before BOR and PIN
    																		   Yes: power was applied (a cold start)*/

    if ((flags & RCC_CSR_BORRSTF)  != 0u) { return WATCHDOG_RESET_BROWNOUT; }/*Is the brown-out flag on?
																				Yes: the supply voltage dipped too low*/

    if ((flags & RCC_CSR_PINRSTF)  != 0u) { return WATCHDOG_RESET_PIN; }/*Is the reset button flag on? Last, since other resets set it
    																	  Yes: someone pressed the reset button*/

    return WATCHDOG_RESET_UNKNOWN;/*No flag was on, so the reason is unknown*/
}
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_Init*/
/*Saves the reset value*/
/*Returns true if setup worked, false if it failed*/
bool Watchdog_Init(void)
{
    s_reset_reason = Watchdog_ReadResetReason();/*latch why the board last reset*/

                 /* "|=" turns on one bit and leaves the others alone*/
    RCC_CSR_REGISTER |= RCC_CSR_RMVF;/*RMVF clears the flags so the next reset shows its own cause */

  /*BaseType_t = a FreeRTOS whole-number type*/
    BaseType_t created = xTaskCreate(Watchdog_SupervisorTask, "watchdog",/*fcn the task runs*/
                                     configMINIMAL_STACK_SIZE * 2U, NULL,/*stack (memory), in words*/
                                     SUPERVISOR_PRIORITY, NULL);/*task priority (4); NULL: no handle needed back*/
                     /*pdPASS = FreeRTOS's "success" value*/
    return (created == pdPASS);/*true only if FreeRTOS created the supervisor task*/
}
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_GetResetReason*/
/*Returns the reset value*/
/*Signature from .h: WatchdogResetReason_t Watchdog_GetResetReason(void)*/
/*Lets other subsystems ask why the board last reset*/
WatchdogResetReason_t Watchdog_GetResetReason(void)
{
    /*Hand back the value Watchdog_Init saved earlier */
    return s_reset_reason;
}
/*--------------------------------------------------------------------------------------------*/
/*Watchdog_Start*/
/*Resets every channel's clock to now and prints the channel count*/
bool Watchdog_Start(void)/*Called once, after all register*/
{
    uint32_t channel_count = 0u;/*Counts registered channels*/
    taskENTER_CRITICAL();/*Block task switches while editing*/
    TickType_t now = xTaskGetTickCount();/*Read the clock once*/
    for (uint32_t index = 0u;/*Begin at slot 0*/
         index < WATCHDOG_MAX_CHANNELS; index++) {/*Every slot*/
        if (s_channels[index].in_use != 0u) {/*Registered only*/
            s_channels[index].last_kick = now;/*Kicked just now*/
            channel_count++;/*Count this channel*/
        }
    }
    taskEXIT_CRITICAL();/*Allow task switches again*/
    hh_print("[HH] watchdog started, ");/*Print the first part*/
    hh_print_u32(channel_count);/*Print the number*/
    hh_println(" channels");/*Print the end, then new line*/
    return true;/*No failure possible yet: success*/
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
