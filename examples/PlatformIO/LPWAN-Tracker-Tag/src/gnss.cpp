/**
 * @file gnss.cpp
 * @author Bernd Giesecke (bernd.giesecke@rakwireless.com)
 * @brief GNSS functions and task
 * @version 0.4
 * @date 2026-11-28
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "app.h"
#include <ArduinoNmeaParser.h>

void onGgaUpdate(nmea::GgaData const);
void onRmcUpdate(nmea::RmcData const);

// The GNSS object
// TinyGPSPlus g_rak12501_gnss; // RAK12501_GNSS
ArduinoNmeaParser parser(onRmcUpdate, onGgaUpdate);

/** LoRa task handle */
TaskHandle_t gnss_task_handle;
/** GPS reading task */
void gnss_task(void *pvParameters);

/** Semaphore for GNSS aquisition task */
SemaphoreHandle_t g_gnss_sem;

/** GNSS polling function */
bool poll_gnss(void);

/** Flag if location was found */
volatile bool last_read_ok = false;

/** Flag if a last location is stored */
bool has_last_location = false;

/** Flag if GNSS is serial or I2C */
bool i2c_gnss = false;

/** The GPS module to use */
uint8_t gnss_option = 0;

/** Flag if acquisition is active */
volatile bool gnss_active = false;

/** Switcher between different fake locations */
uint8_t fake_gnss_selector = 0;

int64_t fake_latitude[] = {144213730, 414861950, -80533010, -274789700};
int64_t fake_longitude[] = {1210069140, -816814860, -349049060, 1530410440};

// PH 144213730, 1210069140, 35.000 // Ohio 414861950, -816814860 // Recife -80533010, -349049060 // Brisbane -274789700, 1530410440

int64_t latitude = 0;
int64_t longitude = 0;
int32_t altitude = 0;
int32_t accuracy = 0;
uint8_t sat_num = 0;

bool has_valid = false;

/**
 * @brief Initialize GNSS module
 *
 * @return true if GNSS module was found
 * @return false if no GNSS module was found
 */
bool init_gnss(void)
{
	if (gnss_option == NO_GNSS_INIT)
	{
		// RAK12501 initialization, just assume that it is really there
		gnss_option = RAK12501_GNSS;
		MYLOG("GNSS", "Initialize RAK12501");
		Serial1.begin(9600);
		return true;
	}
	else
	{
		Serial1.begin(9600);
		while (!Serial1)
			;
		gnss_option = RAK12501_GNSS;
		return true;
	}
	return false;
}

void onRmcUpdate(nmea::RmcData const rmc)
{
}

void onGgaUpdate(nmea::GgaData const gga)
{
	if (gga.fix_quality != nmea::FixQuality::Invalid)
	{
		if (gga.source == nmea::GgaSource::GPS)
			MYLOG("GNSS","GPS");
		else if (gga.source == nmea::GgaSource::GLONASS)
			MYLOG("GNSS", "GLONASS");
		else if (gga.source == nmea::GgaSource::Galileo)
			MYLOG("GNSS", "Galileo");
		else if (gga.source == nmea::GgaSource::GNSS)
			MYLOG("GNSS", "GNSS");
		else if (gga.source == nmea::GgaSource::BDS)
			MYLOG("GNSS", "BDS");

		MYLOG("GNSS","Lon %.4f", gga.longitude);
		MYLOG("GNSS", "Lat %.4f", gga.latitude);
		MYLOG("GNSS", "Alt %.2f", gga.altitude);
		MYLOG("GNSS", "HDOP %.4f", gga.hdop);
		MYLOG("GNSS", "Sat %d", gga.num_satellites);

		latitude = (uint64_t)(gga.latitude * 10000000.0);
		longitude = (uint64_t)(gga.longitude * 10000000.0);
		altitude = (uint32_t)(gga.altitude * 1000);
		accuracy = gga.hdop * 100;
		sat_num = gga.num_satellites;
		has_valid = true;
		has_last_location = true;

#if MY_DEBUG > 0
		if (!buzzer_status)
		{
			buzzer_start(300);
		}
#endif
	}
}

/**
 * @brief Check GNSS module for position
 *
 * @return true Valid position found
 * @return false No valid position
 */
bool poll_gnss(void)
{
	MYLOG("GNSS", "poll_gnss");

	last_read_ok = false;

	time_t check_limit = 120000;
	// if (has_last_location)
	// {
	// 	check_limit = 60000;
	// }

	Serial1.begin(9600);

#if FAKE_GPS > 0
	check_limit = 1000;
#endif
	MYLOG("GNSS", "GNSS timeout %ld", (long int)check_limit);

	MYLOG("GNSS", "Using RAK12501");

	has_valid = false;

	time_t start_acq = millis();
	time_t end_acq = start_acq;
	end_acq = end_acq + check_limit;
	MYLOG("GNSS", "Start %ld End %ld", (long int)start_acq, (long int)end_acq);

	while (millis() < end_acq)
	{
		while (Serial1.available() > 0)
		{
			parser.encode((char)Serial1.read());

			if (has_valid)
			{
				break;
			}
		}

		if (has_valid)
		{
			last_read_ok = true;
			break;
		}
		if (millis() >= end_acq)
		{
			break;
		}
	}

	MYLOG("GNSS", "Acquistion attempt finished");

	if (last_read_ok)
	{
		if ((latitude == 0) && (longitude == 0))
		{
			last_read_ok = false;
			return false;
		}

		// Save extended precision, not Cayenne LPP compatible
		g_solution_data.addGNSS_6(LPP_CHANNEL_GPS, latitude, longitude, altitude);
		g_solution_data.addDigitalInput(12, sat_num);
		g_solution_data.addDigitalInput(11, accuracy);

		return true;
	}
	else
	{
		// No location found
#if FAKE_GPS > 0
		/// \todo Enable below to get a fake GPS position if no location fix could be obtained
		// PH 144213730, 1210069140, 35.000 // Ohio 414861950, -816814860 // Recife -80533010, -349049060 // Brisbane -274789700, 1530410440
		latitude = fake_latitude[fake_gnss_selector];
		longitude = fake_longitude[fake_gnss_selector];
		fake_gnss_selector++;
		if (fake_gnss_selector == 4)
		{
			fake_gnss_selector = 0;
		}
		altitude = 35000;
		accuracy = 100;
		sat_num = 12;

		// Save extended precision, not Cayenne LPP compatible
		g_solution_data.addGNSS_6(LPP_CHANNEL_GPS, latitude, longitude, altitude);
		g_solution_data.addDigitalInput(12, sat_num);
		g_solution_data.addDigitalInput(11, accuracy);

		last_read_ok = true;
		has_last_location = true;
		return true;
#endif
	}

	MYLOG("GNSS", "No valid location found");
	last_read_ok = false;

	return false;
}

/**
 * @brief Task to read from GNSS module without stopping the loop
 *
 * @param pvParameters unused
 */
void gnss_task(void *pvParameters)
{
	MYLOG("GNSS", "GNSS Task started");

	while (1)
	{
		if (xSemaphoreTake(g_gnss_sem, portMAX_DELAY) == pdTRUE)
		{
			gnss_active = true;
			MYLOG("GNSS", "GNSS Task wake up");
			digitalWrite(LED_BLUE, HIGH);
			// Get location
			bool got_location = poll_gnss();
			MYLOG("GNSS", "+EVT:LOCATION %s\n", got_location ? "FIX" : "NOFIX");

			if (g_task_sem != NULL)
			{
				taskEventSet(GNSS_FIN);
				// Wake up task to send initial packet
				xSemaphoreGive(g_task_sem);
			}
			MYLOG("GNSS", "GNSS Task finished");
			digitalWrite(LED_BLUE, LOW);
		}
	}
}

void getLastPosition(void)
{
	// Save last knonw location
	g_solution_data.addGNSS_6(LPP_CHANNEL_GPS, latitude, longitude, altitude);
	g_solution_data.addDigitalInput(12, sat_num);
	g_solution_data.addDigitalInput(11, accuracy);
}