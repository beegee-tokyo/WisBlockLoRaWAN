/**
 * @file buzzer.cpp
 * @author Bernd Giesecke (bernd@giesecke.tk)
 * @brief Buzzer init and usage functions
 * @version 0.1
 * @date 2026-11-28
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "app.h"

/** Timer for buzzer on/off */
SoftwareTimer buzzer_toggle;

/** Flag for buzzer status */
volatile bool buzzer_status = false;

/**
 * @brief Timer callback to switch buzzer on/off
 *
 * @param unused TimerHandle_t
 */
void toggle_buzzer(TimerHandle_t unused)
{
	if (buzzer_status)
	{
		noTone(BUZZER_PIN);
		digitalWrite(BUZZER_PIN, LOW);
		buzzer_status = false;
	}
	else
	{
		tone(BUZZER_PIN, 495, 0);
		buzzer_status = true;
	}
}

/**
 * @brief Initialize the buzzer port and play short tone
 *
 */
void init_buzzer(void)
{
	MYLOG("BUZ", "Initialize Buzzer");
	Serial.flush();
	pinMode(BUZZER_PIN, OUTPUT);

	MYLOG("BUZ", "Buzzer init on");
	Serial.flush();
	tone(BUZZER_PIN, 494, 1500);
	delay(500);
	MYLOG("BUZ", "Buzzer init off");
	Serial.flush();
	noTone(BUZZER_PIN);

	digitalWrite(BUZZER_PIN, LOW);

	MYLOG("BUZ", "Create timer");
	Serial.flush();
	// Create timer for buzzer handling
	buzzer_toggle.begin(500, toggle_buzzer, NULL, false);
}

/**
 * @brief Start the buzzer on/off timer
 *
 */
void buzzer_start(unsigned int frequency)
{
	buzzer_activ(true, frequency);
	buzzer_status = true;
	buzzer_toggle.start();
}

/**
 * @brief Stop the buzzer timer
 *
 */
void buzzer_end(void)
{
	buzzer_toggle.stop();
	buzzer_activ(false, 0);
	buzzer_status = false;
}

/**
 * @brief Activate/deactivate the buzzer
 *
 * @param is_active if TRUE, switch the buzzer on, if FALSE, switch the buzzer off
 */
void buzzer_activ(bool is_active, unsigned int frequency)
{
	if (is_active)
	{
		tone(BUZZER_PIN, frequency, 0);
	}
	else
	{
		noTone(BUZZER_PIN);
		digitalWrite(BUZZER_PIN, LOW);
	}
}