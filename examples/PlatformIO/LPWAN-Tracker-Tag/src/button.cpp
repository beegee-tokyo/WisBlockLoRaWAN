/**
 * @file button.cpp
 * @author Bernd Giesecke (bernd@giesecke.tk)
 * @brief Button handler
 * @version 0.1
 * @date 2026-11-28
 * 
 * @copyright Copyright (c) 2026
 * 
 */
#include "app.h"
#include "OneButton.h"
#include <nrf_nvic.h>

/** Button GPIO */
#define BUTTON_INT WB_IO5

/** Timer for VOC measurement */
SoftwareTimer button_check;

// Flag if button timer is already running
bool timer_running = false;

/** Flag if settings UI is active */
volatile bool settings_ui = false;

/** Flag if display is on or off */
bool screen_off = false;

/** Selected item in UI */
uint8_t selected_item = 0;

/** Flag for button event */
uint8_t g_clicks = 0;

/**
 * @brief Button instance
 * 		First parameter is interrupt input for button
 * 		Second parameter defines button pushed states:
 * 			true if active low (LOW if pressed)
 * 			false if active high (HIGH if pressed)
 */
OneButton button(BUTTON_INT, true);

/**
 * @brief Button interrupt callback
 * 		calls button.tick() to process status
 * 		start a timer to frequently repeat button status process until event is handled
 *
 */
void checkTicks(void)
{
	// Button interrupt, call tick()
	button.tick();
	// If not already running, start the timer to frequently check the button status
	if (!timer_running)
	{
		timer_running = true;
		button_check.start();
	}
}

/**
 * @brief Single click has dual functions
 * - when outside settings, toggle to settings screen
 * - when inside settings, select menu item 1
 *
 */
void singleClick(void)
{
	button_check.stop();
	timer_running = false;

	// Handle in main loop
	g_clicks = 1;
	taskEventSet(BUTTON);
	// Wake up task to handle Button
	xSemaphoreGive(g_task_sem);
}

/**
 * @brief Double click has dual functions
 * - when outside settings, do nothing
 * - when inside settings, select current item
 *
 */
void doubleClick(void)
{
	button_check.stop();
	timer_running = false;

	// Handle in main loop
	g_clicks = 2;
	taskEventSet(BUTTON);
	// Wake up task to handle Button
	xSemaphoreGive(g_task_sem);
}

/**
 * @brief Multi click detection is not used (yet)
 *
 */
void multiClick(void)
{
	button_check.stop();
	timer_running = false;

	// Handle in main loop
	g_clicks = button.getNumberClicks();
	taskEventSet(BUTTON);
	// Wake up task to handle Button
	xSemaphoreGive(g_task_sem);
}

bool long_press_processed = false;

void longPressCheck(void *oneButton)
{
	// MYLOG("BTN", "LP %ld ms", ((OneButton *)oneButton)->getPressedMs());
	if ((((OneButton *)oneButton)->getPressedMs() > 1500) && !long_press_processed)
	{
		long_press_processed = true;
		MYLOG("BTN", "Long Press");
		button_check.stop();
		timer_running = false;
		g_clicks = 255;
		taskEventSet(BUTTON);
		// Wake up task to handle Button
		xSemaphoreGive(g_task_sem);
	}
}

void longPressStop(void *oneButton)
{
	MYLOG("BTN", "LP %ld ms", ((OneButton *)oneButton)->getPressedMs());
	long_press_processed = false;
}

/**
 * @brief Timer callback after a button push event was detected.
 * 		Needed to continue to check the button status
 *
 * @param unused
 */
void check_button(TimerHandle_t unused)
{
	button.tick();
}

void init_button(void)
{
	// Setup interrupt routine
	attachInterrupt(digitalPinToInterrupt(BUTTON_INT), checkTicks, CHANGE);

	// Setup the different callbacks for button events
	button.attachClick(singleClick);
	button.attachDoubleClick(doubleClick);
	button.attachMultiClick(multiClick);
	button.setLongPressIntervalMs(500);
	button.attachDuringLongPress(longPressCheck, &button);
	button.attachLongPressStop(longPressStop, &button);

	// Create timer for button handling
	button_check.begin(10, check_button, NULL, true);
}
