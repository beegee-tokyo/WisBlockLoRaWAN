/**
 * @file acc.cpp
 * @author Bernd Giesecke (bernd.giesecke@rakwireless.com)
 * @brief 3-axis accelerometer functions
 * @version 0.4
 * @date 2026-11-28
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "app.h"

static void acc_write_reg(uint8_t reg, uint8_t val);
static uint8_t acc_read_reg(uint8_t reg);
bool init_acc(void);
void read_acc(void);
void acc_int_callback(void);

/** Flag if ACC values should be included in the payload */
bool g_submit_acc = false;

#define ACC_I2C_ADDR 0x19	// check your board: 0x18 or 0x19 depending on SA0
#define ACC_INT1_PIN WB_IO1 // adjust to the pin INT1 is wired to

// LIS2DH12 registers
#define REG_CTRL_REG2 0x21
#define REG_CTRL_REG3 0x22
#define REG_CTRL_REG5 0x24
#define REG_CTRL_REG6 0x25
#define REG_REFERENCE 0x26
#define REG_INT1_CFG 0x30
#define REG_INT1_SRC 0x31
#define REG_INT1_THS 0x32
#define REG_INT1_DUR 0x33

// Motion threshold: 1 LSB = 16 mg at +/-2 g
#define ACC_MOTION_THS 0x08 // 8 * 16 mg = 128 mg (start here, tune up or down)
#define ACC_MOTION_DUR 0x04 // 4 samples at 100 Hz = 160 ms

SPARKFUN_LIS2DH12 acc;

float acc_x = 0.0f, acc_y = 0.0f, acc_z = 0.0f; // in mg

static void acc_write_reg(uint8_t reg, uint8_t val)
{
	Wire.beginTransmission(ACC_I2C_ADDR);
	Wire.write(reg);
	Wire.write(val);
	Wire.endTransmission();
}

static uint8_t acc_read_reg(uint8_t reg)
{
	Wire.beginTransmission(ACC_I2C_ADDR);
	Wire.write(reg);
	Wire.endTransmission(false);
	Wire.requestFrom((uint8_t)ACC_I2C_ADDR, (uint8_t)1);
	return Wire.available() ? Wire.read() : 0;
}

bool init_acc(void)
{
	Wire.begin();

	// 1) check that the sensor is connected
	if (!acc.begin(ACC_I2C_ADDR, Wire))
	{
		MYLOG("ACC", "ACC sensor initialization failed");
		return false;
	}
	if (!acc.isConnected())
	{
		MYLOG("ACC", "ACC sensor connection check failed");
		return false;
	}

	// 2) stup GPIO for interrupt
	pinMode(INT1_PIN, INPUT_PULLUP);

	// 3) data rate 100 Hz, +/-2 g range
	acc.setDataRate(LIS2DH12_ODR_100Hz);
	acc.setScale(LIS2DH12_2g);

	// 4) interrupt 1 on any X/Y/Z motion
	// High-pass filter on the INT1 path removes gravity, so only motion triggers
	acc_write_reg(REG_CTRL_REG2, 0x01); // HP_IA1 = 1, normal mode
	acc_read_reg(REG_REFERENCE);		// reset the filter reference

	acc_write_reg(REG_CTRL_REG3, 0x40); // route INT1 function to the INT1 pin
	acc_write_reg(REG_CTRL_REG5, 0x08); // LIR_INT1 = 1: latch interrupt until INT1_SRC is read
	acc_write_reg(REG_CTRL_REG6, 0x02); // active LOW

	// 5) interrupt polarity active LOW
	acc_write_reg(REG_CTRL_REG6, 0x02); // INT_POLARITY = 1

	acc_write_reg(REG_INT1_THS, ACC_MOTION_THS);
	acc_write_reg(REG_INT1_DUR, ACC_MOTION_DUR); // trigger immediately
	acc_write_reg(REG_INT1_CFG, 0x2A); // ZHIE | YHIE | XHIE, OR combination

	acc_read_reg(REG_INT1_SRC); // clear anything pending from startup

	attachInterrupt(INT1_PIN, acc_int_callback, FALLING);

	clear_acc_int();
	return true;
}

/**
 * @brief Read ACC X, Y and Z values
 * 		Used only for debug, the values are not transmitted over LoRa
 *
 */
void read_acc(void)
{
	float acc_x_f = acc.getX();
	float acc_y_f = acc.getY();
	float acc_z_f = acc.getZ();

	MYLOG("ACC", "X %.3f", acc_x_f);
	MYLOG("ACC", "Y %.3f", acc_y_f);
	MYLOG("ACC", "Z %.3f", acc_z_f);

	if (g_submit_acc)
	{
		g_solution_data.addAccelerometer(LPP_ACC, acc_x_f, acc_y_f, acc_z_f);
	}
}

/**
 * @brief ACC interrupt handler
 * @note gives semaphore to wake up main loop
 *
 */
void acc_int_callback(void)
{
	if (g_task_sem != NULL)
	{
		MYLOG("ACC","Int triggered");
		Serial.flush();
		taskEventSet(ACC_TRIGGER);
		// Wake up task to send initial packet
		xSemaphoreGive(g_task_sem);
	}
}

/**
 * @brief Clear ACC interrupt register to enable next wakeup
 *
 */
void clear_acc_int(void)
{
	// Clear the interrupt
	acc_read_reg(REG_INT1_SRC);	 // releases the latched INT1 line
	acc_read_reg(REG_REFERENCE); // optional: reset HP filter baseline to avoid an immediate retrigger
}
