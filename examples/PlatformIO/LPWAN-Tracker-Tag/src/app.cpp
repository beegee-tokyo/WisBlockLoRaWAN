/**
 * @file app.cpp
 * @author Bernd Giesecke (bernd.giesecke@rakwireless.com)
 * @brief Application specific functions. Mandatory to have init_app(),
 *        app_event_handler(), ble_data_handler(), lora_data_handler()
 *        and lora_tx_finished()
 * @version 0.5
 * @date 2026-11-28
 *
 * @copyright Copyright (c) 2026
 *
 */

#include "app.h"

WisBlockLoRaWAN lora;
WisBlockLoRaAT at_serial;

/** Network mode */
WisBlockWorkMode current_mode;

/** Flag if LoRaWAN has joined */
bool g_lpwan_has_joined = false;

/** Set the device name, max length is 10 characters */
char g_ble_dev_name[10] = "RAK-GNSS";

/** Flag if transmission is active */
bool tx_active = false;

/** Battery level uinion */
batt_s batt_level;

/** Flag if delayed sending is already activated */
bool delayed_active = false;

/** Minimum delay between sending new locations, set to 45 seconds */
time_t min_delay = 45000;

// Forward declaration
void send_delayed(TimerHandle_t unused);

/** Send Fail counter **/
uint8_t send_fail = 0;

/** Flag for low battery protection */
bool low_batt_protection = false;

/** Initialization result */
bool init_result = true;

/** GPS precision */
bool g_gps_prec_6 = true;

/** Flag if GNSS module was found */
bool gnss_ok = true;
/** Flag if ACC module was found */
bool acc_ok = true;

/** Battery level in LoRaWAN format 0 to 254 for 1 to 100% */
uint8_t g_batt_lora = 255;

/** Packet buffer */
WisCayenne g_solution_data(255);

/** Semaphore used by events to wake up loop task */
SemaphoreHandle_t g_task_sem = NULL;
/** Flag for the event type */
volatile uint16_t g_task_event_type = 0;
/** Timer to wakeup task frequently and send message */
TimerHandle_t g_task_wakeup_timer;

/**
 * @brief Arduino setup function
 *
 * Starts the serial port and the library.
 */
void setup(void)
{
	pinMode(LED_BLUE, OUTPUT);
	pinMode(LED_GREEN, OUTPUT);
	pinMode(WB_IO2, OUTPUT);
	digitalWrite(LED_GREEN, HIGH);
	digitalWrite(LED_BLUE, LOW);

	// Create the task event semaphore
	g_task_sem = xSemaphoreCreateBinary();
	// Initialize semaphore
	xSemaphoreGive(g_task_sem);
	// Take the semaphore so the loop will go to sleep until an event happens
	xSemaphoreTake(g_task_sem, 10);

	// Create the GNSS event semaphore
	g_gnss_sem = xSemaphoreCreateBinary();
	// Initialize semaphore
	xSemaphoreGive(g_gnss_sem);
	// Take semaphore
	xSemaphoreTake(g_gnss_sem, 10);

	Serial.begin(115200);

	time_t serial_timeout = millis();
	// On nRF52840 the USB serial is not available immediately
	while (!Serial)
	{
		delay(500);
		if ((millis() - serial_timeout) < 5000)
		{
			delay(100);
			digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN));
		}
		else
		{
			break;
		}
	}
	digitalWrite(LED_GREEN, LOW);
	digitalWrite(LED_BLUE, LOW);

	// Announce module
	Serial.println("==========================================================");
	Serial.println("WisBlock Basic Modem example application");
	Serial.println("==========================================================");
	MYLOG("SETUP", "If device is not configured, it will stay in a loop until");
	MYLOG("SETUP", "LoRaWAN credentials and region are setup with AT commands.");
	MYLOG("SETUP", "Then reboot the device");
	MYLOG("SETUP", "==========================================================");

	// Initialize battery readings
	init_batt();

	// Start LoRa engine
	lora.begin();

	// Enable LoRa background task
	lora.enableBackgroundTask();

	// Start AT command engine
	at_serial.begin(lora, Serial);
	if (!at_serial.enableBackgroundRx())
	{
		MYLOG("SETUP", "AT command USB RX hook failed");
	}

	// Setup callbacks
	lora.onJoinSuccess(onJoined);
	lora.onJoinFailed(onJoinFailed);
	lora.onLoRaWANTxFinished(onTxDone);
	lora.onLoRaWANRxFinished(onRxDone);
	lora.onTimeRequestAnswer(onTimeAnswer);
	lora.onLinkCheckAnswer(onLinkCheck);
	lora.onDeviceStatusRequest(onDeviceStatus);

	// Initialize the timer for frequent sending
	g_task_wakeup_timer = xTimerCreate(NULL, mypdMS_TO_TICKS(120 * 1000), true, NULL, periodic_wakeup);

	// Start the I2C bus
	Wire.begin();
	Wire.setClock(400000);

	// Power up the GNSS chip
	digitalWrite(WB_IO2, HIGH);
	delay(100);

	// Initialize GNSS module
	gnss_ok = init_gnss();

	// Initialize ACC sensor
	acc_ok = init_acc();

	// Initialize the button
	init_button();

	// Initialize the buzzer
	init_buzzer();

	// Power down the GNSS chip
	digitalWrite(WB_IO2, LOW);
	delay(100);

	// Send repeat time set to 120 seconds
	min_delay = 120000;

	if (gnss_ok)
	{
		Serial.printf("+EVT:GNSS OK\n");
	}
	else
	{
		Serial.printf("+EVT:GNSS FAIL\n");
		init_result = false;
	}
	if (acc_ok)
	{
		Serial.printf("+EVT:ACC OK\n");
	}
	else
	{
		Serial.printf("+EVT:ACC FAIL\n");
		init_result = false;
	}

	g_solution_data.reset();

	// If P2P mode GNSS task needs to be started here
	WisBlockWorkMode current_mode = lora.getWorkMode();
	if (current_mode == WISBLOCK_MODE_LORAWAN) // LoRaWAN
	{
		digitalWrite(LED_BLUE, HIGH);
	}
	else // LoRa P2P
	{
		// Prepare GNSS task
		if (!xTaskCreate(gnss_task, "LORA", 4096, NULL, TASK_PRIO_LOW, &gnss_task_handle))
		{
			MYLOG("APP", "Failed to start GNSS task");
		}
		g_lpwan_has_joined = true;
		taskEventSet(STATUS);
	}

	// Get current battery level for device status check
	g_batt_lora = get_lora_batt();
}

/**
 * @brief Application specific event handler
 *        Requires as minimum the handling of STATUS event
 *        Here you handle as well your application specific events
 */
void loop(void)
{
	// Switch off green LED to show we go to sleep
	digitalWrite(LED_GREEN, LOW);
	delay(10);

	// Wait until semaphore is released (FreeRTOS)
	xSemaphoreTake(g_task_sem, portMAX_DELAY);
	MYLOG("APP", "Wakeup");

	while (g_task_event_type != NO_EVENT)
	{
		// Get current battery level for device status check
		g_batt_lora = get_lora_batt();

		// Timer triggered event
		if ((g_task_event_type & STATUS) == STATUS)
		{
			taskEventClear(N_STATUS);

			if (tx_active)
			{
				MYLOG("APP", "Transmission still active");
				break;
			}
			if (gnss_active)
			{
				MYLOG("APP", "Acquisition still active");
				break;
			}
			MYLOG("APP", "Timer wakeup");

			// Get battery level
			batt_level.batt16 = read_batt() / 10;
			g_solution_data.addVoltage(LPP_CHANNEL_BATT, read_batt() / 1000);

			// If we have a last location add it.
			if (gnss_option != NO_GNSS_INIT)
			{
				if (has_last_location)
				{
					getLastPosition();
				}
			}

			// Send only the battery level over LoRaWAN
			if (lora.sendLoRaWAN(1, g_solution_data.getBuffer(), g_solution_data.getSize()))
			{
				MYLOG("APP", "Packet enqueued");
			}
			else
			{
				MYLOGE("APP", "LoRaWAN send failed");
			}
			g_solution_data.reset();
		}

		// ACC trigger event
		if ((g_task_event_type & ACC_TRIGGER) == ACC_TRIGGER)
		{
			taskEventClear(N_ACC_TRIGGER);
			if (g_lpwan_has_joined)
			{
				if (gnss_active)
				{
					MYLOGE("APP", "GNSS reading active");
					break;
				}
				MYLOG("APP", "ACC triggered");
				read_acc();

				// Power up the GNSS chip
				digitalWrite(WB_IO2, HIGH);
				delay(100);

				// Start the location acquisition
				if (gnss_option != NO_GNSS_INIT)
				{
					// Start the GNSS location tracking
					xSemaphoreGive(g_gnss_sem);
					// Reset the standard timer
					xTimerChangePeriod(g_task_wakeup_timer, mypdMS_TO_TICKS(120 * 1000), 0); // Set send time to original setting
				}
				else
				{
					MYLOG("APP", "No GNSS chip!");
					clear_acc_int();
				}
			}
			else
			{
				clear_acc_int();
			}
		}

		// GNSS location search finished
		if ((g_task_event_type & GNSS_FIN) == GNSS_FIN)
		{
			taskEventClear(N_GNSS_FIN);

			MYLOG("APP", "GNSS finished");
			gnss_active = false;

			// Power down the GNSS chip if it found a location
			if (last_read_ok)
			{
				digitalWrite(WB_IO2, LOW);
				delay(100);
			}
			// Get battery level
			batt_level.batt16 = read_batt() / 10;
			g_solution_data.addVoltage(LPP_CHANNEL_BATT, read_batt() / 1000);

#if MY_DEBUG == 1
			uint8_t *packet_buff = g_solution_data.getBuffer();
			for (int idx = 0; idx < g_solution_data.getSize(); idx++)
			{
				Serial.printf("%02X", packet_buff[idx]);
			}
			Serial.println("");
			Serial.printf("Packetsize %d\n", g_solution_data.getSize());
#endif

				// Send only the battery level over LoRaWAN
				if (lora.sendLoRaWAN(1, g_solution_data.getBuffer(), g_solution_data.getSize()))
				{
					MYLOG("APP", "Packet enqueued");
				}
				else
				{
					MYLOGE("APP", "loRaWAN send failed");
				}
			g_solution_data.reset();
		}

		// Device joined LoRaWAN network successfully
		if ((g_task_event_type & LORA_JOIN_FIN) == LORA_JOIN_FIN)
		{
			taskEventClear(N_LORA_JOIN_FIN);
			digitalWrite(LED_BLUE, LOW);
			MYLOG("LOOP", "Device joined LoRaWAN network successfully");
			// Prepare GNSS task
			if (!xTaskCreate(gnss_task, "LORA", 4096, NULL, TASK_PRIO_LOW, &gnss_task_handle))
			{
				MYLOGE("APP", "Failed to start GNSS task");
			}
			xTimerStart(g_task_wakeup_timer, 0);
			g_lpwan_has_joined = true;
		}

		// LoRa TX finished
		if ((g_task_event_type & LORA_TX_FIN) == LORA_TX_FIN)
		{
			taskEventClear(N_LORA_TX_FIN);
			digitalWrite(LED_BLUE, LOW);
			MYLOG("LOOP", "TX finished");
			tx_active = false;
			clear_acc_int();
		}

		// Downlink data received
		if ((g_task_event_type & LORA_DATA) == LORA_DATA)
		{
			taskEventClear(N_LORA_DATA);
			MYLOG("LOOP", "RX %u bytes on port %u, RSSI %d SNR %d", rx_buffered.length, rx_buffered.port, rx_buffered.rssi, rx_buffered.snr);
#if MY_DEBUG > 0
			Serial.print("RX: ");
			if (rx_buffered.length > 0)
			{
				for (int idx = 0; idx < rx_buffered.length; idx++)
				{
					Serial.printf("0x%X ", rx_buffered.data[idx]);
				}
				Serial.println("");
			}
#endif
			//!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!//
			// Add here potential handling of the received data.
			// Cannot be time consuming, because LoRaWAN stack will pull all pending downlinks in a row
			//!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!//
		}

		// Button event
		if ((g_task_event_type & BUTTON) == BUTTON)
		{
			taskEventClear(N_BUTTON);
			if (!buzzer_status)
			{
				buzzer_start(600);
			}
			switch (g_clicks)
			{
			case 255: // Long Push ==> Emergency
				while (tx_active)
				{
					digitalWrite(LED_GREEN, HIGH);
					digitalWrite(LED_BLUE, LOW);
					delay(1000);
					digitalWrite(LED_GREEN, LOW);
					digitalWrite(LED_BLUE, HIGH);
					delay(1000);
				}
				g_solution_data.reset();
				if (has_last_location)
				{
					getLastPosition();
				}
				g_solution_data.addDigitalInput(LPP_AUDIO_ALARM, 255);
				MYLOG("APP", "Send Emergency alert");
				// Send only the battery level over LoRaWAN
				if (lora.sendLoRaWAN(10, g_solution_data.getBuffer(), g_solution_data.getSize()))
				{
					MYLOG("APP", "Packet enqueued");
				}
				else
				{
					MYLOGE("APP", "LoRaWAN send failed");
				}
				g_solution_data.reset();
				break;
			case 3: // 3 clicks ==> request service
				while (tx_active)
				{
					digitalWrite(LED_GREEN, HIGH);
					digitalWrite(LED_BLUE, LOW);
					delay(1000);
					digitalWrite(LED_GREEN, LOW);
					digitalWrite(LED_BLUE, HIGH);
					delay(1000);
				}
				g_solution_data.reset();
				if (has_last_location)
				{
					getLastPosition();
				}
				g_solution_data.addDigitalInput(LPP_AUDIO_ALARM, 128);
				MYLOG("APP", "Send service request");
				if (current_mode == WISBLOCK_MODE_LORAWAN)
				{
					// Send only the battery level over LoRaWAN
					if (lora.sendLoRaWAN(5, g_solution_data.getBuffer(), g_solution_data.getSize()))
					{
						MYLOG("APP", "Packet enqueued");
					}
					else
					{
						MYLOGE("APP", "LoRaWAN send failed");
					}
				}
				else
				{
					// Send only the battery level over LoRa
					lora.sendP2P(g_solution_data.getBuffer(), g_solution_data.getSize());
				}
				g_solution_data.reset();
				break;
			}
		}
	}
	Serial.flush();
}

/**
 * @brief Timer function used to avoid sending packages too often.
 * 			Delays the next package by 10 seconds
 *
 * @param unused
 * 			Timer handle, not used
 */
void send_delayed(TimerHandle_t unused)
{
	if (g_task_sem != NULL)
	{
		taskEventSet(STATUS);
		// Wake up task to send initial packet
		xSemaphoreGive(g_task_sem);
	}
}
