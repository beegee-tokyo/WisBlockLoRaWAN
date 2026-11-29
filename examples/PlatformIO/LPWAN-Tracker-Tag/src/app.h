/**
 * @file app.h
 * @author Bernd Giesecke (bernd.giesecke@rakwireless.com)
 * @brief For application specific includes and definitions
 *        Will be included from app.h
 * @version 0.4
 * @date 2024-06-09
 *
 * @copyright Copyright (c) 2024
 *
 */

#ifndef APP_H
#define APP_H

//**********************************************/
//** Set the application firmware version here */
//**********************************************/
// ; major version increase on API change / not backwards compatible
#ifndef SW_VERSION_1
#define SW_VERSION_1 1
#endif
// ; minor version increase on API change / backward compatible
#ifndef SW_VERSION_2
#define SW_VERSION_2 0
#endif
// ; patch version increase on bugfix, no affect on API
#ifndef SW_VERSION_3
#define SW_VERSION_3 0
#endif

#include <Arduino.h>
/** Add you required includes after Arduino.h */
#include <Wire.h>

/** Include the LoRaWAN library */
#include <WisBlockLoRaWAN.h>
#include <WisBlockLoRaAT.h>
#include <nrfx_power.h>
#include "battery.h"

// Debug output set to 0 to disable app debug output
#ifndef MY_DEBUG
#define MY_DEBUG 0
#endif

#if MY_DEBUG > 0
#define MYLOG(tag, ...)           \
	do                            \
	{                             \
		if (tag)                  \
			PRINTF("[%s] ", tag); \
		PRINTF(__VA_ARGS__);      \
		PRINTF("\n");             \
		Serial.flush();           \
	} while (0)
#define MYLOGE(tag, ...)          \
	do                            \
	{                             \
		if (tag)                  \
			PRINTF("[%s] ", tag); \
		PRINTF(__VA_ARGS__);      \
		PRINTF("\n");             \
		Serial.flush();           \
	} while (0)

#else
#define MYLOG(...)
#define MYLOGE(...)
#endif

// LoRaWAN library
extern WisBlockLoRaWAN lora;
extern WisBlockLoRaAT at_serial;

/** Application stuff */
/** Application events */
#define NO_EVENT 0
#define STATUS           0b0000000000000001
#define N_STATUS         0b1111111111111110
#define LINK_CHECK       0b0000000000000010
#define N_LINK_CHECK     0b1111111111111101
#define LORA_JOIN_FAIL   0b0000000000000100
#define N_LORA_JOIN_FAIL 0b1111111111111011
#define LORA_DATA        0b0000000000001000
#define N_LORA_DATA      0b1111111111110111
#define LORA_TX_FIN      0b0000000000010000
#define N_LORA_TX_FIN    0b1111111111101111
#define LORA_JOIN_FIN    0b0000000000100000
#define N_LORA_JOIN_FIN  0b1111111111011111
#define LORA_TIME        0b0000000001000000
#define N_LORA_TIME      0b1111111110111111
#define BUTTON           0b0000000010000000
#define N_BUTTON         0b1111111101111111
#define USB_DATA         0b0000000100000000
#define N_USB_DATA       0b1111111011111111
#define ACC_TRIGGER      0b1000000000000000
#define N_ACC_TRIGGER    0b0111111111111111
#define GNSS_FIN         0b0100000000000000
#define N_GNSS_FIN       0b1011111111111111
#define FORCED           0b0010000000000000
#define N_FORCED         0b1101111111111111

/** Semaphore used by events to wake up loop task */
extern SemaphoreHandle_t g_task_sem;
/** Flag for the event type */
extern volatile uint16_t g_task_event_type;
/** Timer to wakeup task frequently and send message */
extern TimerHandle_t g_task_wakeup_timer;
void periodic_wakeup(TimerHandle_t unused);
// Define alternate pdMS_TO_TICKS that casts uint64_t for long intervals due to limitation in nrf52840 BSP
#define mypdMS_TO_TICKS(xTimeInMs) ((TickType_t)(((uint64_t)(xTimeInMs) * configTICK_RATE_HZ) / 1000))
extern WisBlockRxResult rx_buffered;
;
/** Battery level in LoRaWAN format 0 to 254 for 1 to 100% */
extern uint8_t g_batt_lora;

// Accelerometer stuff
#include <SparkFun_LIS2DH12.h>
#define INT1_PIN WB_IO1 // Slot A or WB_IO3 // Slot C or WB_IO5 // Slot D or WB_IO3 // Slot C or
bool init_acc(void);
void clear_acc_int(void);
void read_acc(void);
void disable_acc(bool disable_int);
extern bool g_submit_acc;
extern bool acc_ok;

// GNSS functions
#define NO_GNSS_INIT 0
#define RAK12500_GNSS 1
#define RAK12501_GNSS 2
bool init_gnss(void);
bool poll_gnss(void);
void gnss_task(void *pvParameters);
void getLastPosition(void);
extern SemaphoreHandle_t g_gnss_sem;
extern TaskHandle_t gnss_task_handle;
extern volatile bool last_read_ok;
extern uint8_t gnss_option;
extern bool gnss_ok;
extern bool g_loc_high_prec;
extern volatile bool gnss_active;
extern int64_t latitude;
extern int64_t longitude;
extern int32_t altitude;
extern int32_t accuracy;
extern byte fix_type;
extern uint8_t sat_num;
extern bool has_last_location;

// LoRaWan functions
#include <wisblock_cayenne.h>
extern WisCayenne g_solution_data;
#define LPP_ACC 64
void onJoined(void);
void onJoinFailed(void);
void onTxDone(const WisBlockTxResult &result);
void onRxDone(const WisBlockRxResult &result);
void onTimeAnswer(bool success, const WisBlockTimeAnswer &t);
void onLinkCheck(bool success, const WisBlockLinkCheckResult &r);
uint8_t onDeviceStatus(void);
extern uint8_t g_last_fport;

// GPS stuff
extern bool g_gps_prec_6;

// Button stuff
void init_button(void);
void check_button(TimerHandle_t unused);
void checkTicks(void);
void singleClick(void);
void doubleClick(void);
void multiClick(void);
void longPressCheck(void *oneButton);
void longPressStop(void *oneButton);
extern uint8_t g_clicks;

// Buzzer stuff
void buzzer_activ(bool is_active, unsigned int frequency);
void init_buzzer(void);
void buzzer_start(unsigned int frequency);
void buzzer_end(void);
#define BUZZER_PIN WB_IO3
extern volatile bool buzzer_status;

/** Battery level uinion */
union batt_s
{
	uint16_t batt16 = 0;
	uint8_t batt8[2];
};
/** Latitude/Longitude value union */
union latLong_s
{
	uint32_t val32;
	uint8_t val8[4];
};

/**
 * The event flags are set from several tasks (LBM task, USB event task,
 * timers) and cleared from loop(), possibly on different cores. A plain
 * "flags |= x" / "flags &= ~x" is a read-modify-write that can lose an event
 * when two of them overlap, so all updates go through these helpers.
 */
#define EVENT_LOCK() taskENTER_CRITICAL()
#define EVENT_UNLOCK() taskEXIT_CRITICAL()

/**
 * @brief Set event flags
 *
 * The event flags are set from several tasks (LBM task, USB event task, timers) and cleared from
 * loop(), possibly on different cores. A plain `flags |= x` is a read-modify-write that can lose an
 * event when two of them overlap, so all updates run in a critical section.
 *
 * @param bits Event flag bits to set, e.g. STATUS
 */
static inline void taskEventSet(uint16_t bits)
{
	EVENT_LOCK();
	g_task_event_type |= bits;
	EVENT_UNLOCK();
}

/**
 * @brief Clear event flags
 *
 * Counterpart of taskEventSet(), runs in a critical section as well.
 *
 * @param mask Inverted event mask, e.g. N_USB_DATA (all bits set except the one to clear)
 */
static inline void taskEventClear(uint16_t mask)
{
	EVENT_LOCK();
	g_task_event_type &= mask;
	EVENT_UNLOCK();
}

#endif
