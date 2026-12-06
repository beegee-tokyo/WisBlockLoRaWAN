/**
 * @file main.h
 * @author Bernd Giesecke (bernd@giesecke.tk)
 * @brief Defines and includes
 * @version 0.1
 * @date 2026-07-16
 * 
 * @copyright Copyright (c) 2026
 * 
 */
/// \todo This must be defined in library or in platformIO.ini
// #define NUMBER_OF_STACKS 1
// #define RP2_103 1
// #define SX126X 1
// #define SX1262 1
// #define REGION_AS_923 1
// #define REGION_AU_915 1
// #define REGION_CN_470 1
// #define REGION_CN_470_RP_1_0 1
// #define REGION_EU_868 1
// #define REGION_EU_433 1
// #define REGION_IN_865 1
// #define REGION_KR_920 1
// #define REGION_RU_864 1
// #define REGION_US_915 1
// #define ADD_CLASS_B 1
// #define ADD_CLASS_C 1
// #define ADD_RELAY_TX 1
// #define ADD_RELAY_RX 1
// #define MODEM_HAL_DBG_TRACE 1

#include <Arduino.h>
#include <SPI.h>
#include <WisBlockLoRaWAN.h>
#include <WisBlockLoRaAT.h>
#include <bitset>
#include <Wire.h>
#include "oled.h"

#include <nrfx_power.h>

/**
 * The event flags are set from several tasks (LBM task, USB event task, timers) and cleared from
 * loop(). A plain "flags |= x" / "flags &= ~x" is a read-modify-write that can lose an event
 * when two of them overlap, so all updates go through the helpers below.
 */
// Event flag values
#define NO_EVENT 0b0000000000000000
#define TX_FIN 0b0000000000000001
#define N_TX_FIN 0b1111111111111110
#define RX_FIN 0b0000000000000100
#define N_RX_FIN 0b1111111111111011
#define RX_ERR 0b0000000000001000
#define N_RX_ERR 0b1111111111110111
