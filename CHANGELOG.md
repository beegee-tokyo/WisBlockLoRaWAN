# WisBlockLoRaWAN
Unified LoRaWAN (Class A/B/C) and LoRa P2P library for RAKwireless WisBlock boards using Semtech SX1262 + LoRa Basics Modem.

Release Notes

Dec 06, 2026 V1.1.0 Improve flash storage for nRF52
- Change usage of filesystem to direct flash write/read, keeps old implementation with filesystem as option
- When first time switching between direct flash write/read and internal file system, it requires to setup the device freshly.

Nov 24, 2026 V1.0.6 Add LA915 region
- New region LA915 (Latin America 915 MHz, unofficial plan used by Everynet and others): `WISBLOCK_REGION_LA915` (14), RUI3 band 12 (`AT+BAND=12`, `setRegion(WISBLOCK_RUI3_BAND_LA915)`). Before, band 12 was refused.
- AU915 based (64 x 125 kHz + 8 x 500 kHz channels, RX1 923.3 MHz + (channel % 8) x 0.6 MHz, RX2 923.3 MHz DR8), but only the first 8 uplink channels (915.2 - 916.6 MHz, DR0 - DR5, mask 0x00FF) are enabled by default and there is no uplink dwell time limit. `AT+MASK` / `setChannelMask()` work as for AU915, except that `0` selects the LA915 default channels (CH0 - CH7) and `0x00FF` enables all channels (with AU915 `0` would open all channels and cancel the LA915 default at every start).
- Vendored as `region_la_915.c/.h/_defs.h` in `src/lbm/.../smtc_real`, enabled with `REGION_LA_915` (`wb_lbm_config.h`, `extra_script.py`). Added `SMTC_MODEM_REGION_LA_915` (15).
- Tested as Class A against Actility ThingPark LNS with LA915 network setting. 

Nov 15, 2026 V1.0.5 Add password protection & FSK AT commands
- Add password protection to block readout of credentials with AT commands
- `AT+SYNCWORD` now sets and reads the FSK sync word (1 to 8 bytes, 2 to 16 hex digits) in FSK mode (`AT+NWM=2`). Before it only changed the LoRa sync word, which has no effect on FSK.
- AT command documentation: added "FSK P2P setup", documented `AT+NWM=2`, `AT+PBR`, `AT+PFDEV` and the FSK variants of `AT+PBW`, `AT+PPL`, `AT+P2P` and `AT+SYNCWORD`. These commands were already in the code but the documentation said they were not implemented.
- Fix output of AT+HWMODEL and AT+HWID commands
- Update output of AT+STATUS

Nov 10, 2026 V1.0.4
- First release for RAK13702 LoRa module with LR2021 (subGHz & 2.4 GHz LoRa)

Oct 19, 2026 V1.0.3
- Fix Class B problem on ESP32-S3 RAK3112/RAK3312

Oct 17, 2026 V1.0.2
- Fix Class B timing and add Class B AT commands and API calls to documentation

Oct 16, 2026 V1.0.1
- Add Class B status callback and status check with AT+CLASS=?. Class B still not tested, waiting for environment.

Oct 13, 2026 V1.0.0
- First release, still testing but confirmed so far:
   - regions US915 AU915, AS923-3, EU868
   - Class A and Class C, Class B not yet tested (I don't have the environment yet)
   - uplinks
   - multicast downlinks
   - AT command
   - multi downlink receive
   - Supports RAK4630/RAK4631, RAK3112/RAK3312, RAK11300/RAK11310 (but limits regarding used platform) and RAK3400/RAk3401 with RAK13300/RAk13302 LoRa transceiver
   - linkcheck request
   - time request
   - device status request

To use library in PlatformIO, use platformio.ini lib_deps      
For latest staging (might be buggy)    
```
lib_deps =
   https://github.com/beegee-tokyo/WisBlockLoRaWAN
```
For latest released
```
lib_deps =
   beegee-tokyo/WisBlockLoRaWAN
```

For Arduino IDE
For latest staging (might be buggy)  
- download the repository as ZIP file and add it to Arduino IDE library folder using the "Add from ZIP file" function.    

For latest released
- Install or update library with ArduinoIDE library manager

## Class B state

- New `WisBlockClassBState` (S0 ... S3, the states of RUI3's `AT+CLASS=?`), callback `onClassBStateChanged()` that is called with the new state on every change, and `getClassBState()`. The library did not report anything about the Class B set-up before.
- `AT+CLASS=?` shows the state for Class B: `AT+CLASS=B,S2`. Class A and C are unchanged.
- Fix: the ping slot periodicity (`setPingSlotPeriodicity()`, `AT+PGSLOT`, `WisBlockLoRaWANSettings::pingSlotPeriodicity`) set before the join never reached the stack, the stack refuses it from a device that is not joined and the result was not checked. The device stayed at the stack default of 7 (one ping slot per 128 s beacon period, up to about two minutes of delay for a Class B downlink). The value is now applied right after the join, before Class B is enabled.

## Documentation

- The file headers of all examples were corrected (three low power / P2P examples carried the header of `BasicLoRaWAN.ino`, the PingPong example had a damaged `@file` name, several had no Doxygen tags at all).
- Every function of the examples and of the library API now has a Doxygen description with `@param` and `@return`. `tools/Doxyfile` generates the documentation: `doxygen tools/Doxyfile`.
- `ATCommandInterface.ino`: the callback parameters were renamed from `r` to `result`, no change in behavior.

## RP2040

- RAK11300/RAK11310 now use the Arduino-Pico core (Arduino IDE) / maxgerhardt platform-raspberrypi (PlatformIO) with FreeRTOS SMP instead of the mbed core; radio on SPI1; AT interface, background task and examples work as on RAK4631/RAK3312. See Creation-Log-From-Claude-AI.md.

## LR2021 2.4 GHz P2P

- New example `LoRaP2PPingPong2G4`: the PingPong example for a RAK3401 + RAK13702 (LR2021) at 2.4 GHz. Tested with two RAK3401 + RAK13702 nodes.
- New P2P bandwidths for the 2.4 GHz band: `WISBLOCK_BW_203`, `WISBLOCK_BW_406`, `WISBLOCK_BW_812`, `WISBLOCK_BW_1000` (LR2021 only, AT bandwidth indexes 10 - 13). The SX126x engine does not know them and falls back to 7.81 kHz.

## LR2021 RX sensitivity (RAK13702)

- The RAK13702 preset now uses a 1.6 V TCXO supply (was 3.3 V, inherited from the RAK13300 preset). Override with `-DWISBLOCK_LR2021_TCXO_VOLTAGE=SX126X_TCXO_CTRL_x_xV`.
- Antenna switch polarity of the RAK13702 from the switch logic checked on the board: sub-GHz DIO7 is now high while receiving (low in TX), 2.4 GHz DIO9 stays high while transmitting (low in RX). The two bands are wired the opposite way round. `-DWISBLOCK_LR2021_RFSW_LF_INVERT` / `-DWISBLOCK_LR2021_RFSW_HF_INVERT` swap one band back for testing. Verified by the P2P and LoRaWAN tests on a RAK3401 + RAK13702, see Creation-Log-From-Claude-AI.md.

## LR2021 LoRaWAN RX windows

- The LR2021 needs about 60 ms longer than the SX1262 from the radio command to being on air, so the RX1 / RX2 windows opened too late and the join accept preamble was missed. The delay reported to the modem stack (`smtc_modem_hal_get_radio_tcxo_startup_delay_ms()`) is now 64 ms longer for an LR2021. Override with `-DWISBLOCK_LR2021_RX_STARTUP_EXTRA_MS=<ms>` (default 64). The value was derived from the join logs, not measured on the chip. With the default the join works on sub-GHz AS923-3 with ChirpStack, TTN and Actility.

## AT commands: password protection for credentials and keys

- New optional password protection for **reading and writing** the LoRaWAN credentials and keys with AT commands. Off by default (nothing changes without a password). `AT+PASSWD=<password>` sets the password and turns the protection on, `AT+UNLOCK=<password>` sends it, `AT+RELOCK` locks again, `AT+PASSDEL` deletes the password and turns the protection off (it stays off, also after a restart, until a password is set again), `AT+PASSWD=?` shows `OFF`, `ON,LOCKED` or `ON,UNLOCKED`.
- While a password is set and was not sent, the queries of `AT+DEVEUI`, `AT+APPEUI` / `AT+JOINEUI`, `AT+APPKEY`, `AT+DEVADDR`, `AT+NWKSKEY`, `AT+APPSKEY` and `AT+LSTMULC`, the writing of the same values, `AT+ADDMULC`, `AT+RMVMULC`, `AT+RESTORE`, `AT+FACTORY` and `ATR` return the new status code `AT_ACCESS_ERROR` and do nothing. Changing or deleting a password needs the unlocked state. The password is 4 - 32 printable characters, case sensitive.
- Wrong passwords: after 5 in a row `AT+UNLOCK` refuses every attempt for 30 seconds, then allows one attempt, a wrong one blocks again. The count is kept in the flash (`wb_pwfail`, written only when it changes, at most 5 times per series of wrong passwords) until the right password is sent, so a reset or power cycle does not clear it: after a restart the first attempt is possible 30 seconds after the start.
- The password is stored as a salted SHA-256 hash (1000 rounds, salt = unique ID of the chip) in its own flash entry (`wb_pwd`), `AT+SAVE`, `AT+RESTORE`, `AT+FACTORY` and `ATR` do not change it. New source files `WisBlockPassword.h` / `.cpp` (no hardware dependency).
- Not protected: `ATZ`, `AT+SAVE`, the API in your own code, the flash contents, the serial line. Not tested on a board yet.
- `AT+SN=?`: the code that reads the unique ID moved into a helper, the output is unchanged.

## Documentation: device setup

- New document `WisBlockLoRaWAN-Device-Setup.md`: required settings in the Arduino IDE and PlatformIO for the RAK4631, RAK3312, RAK11310, RAK3401 + RAK13300 / RAK13302 and RAK3401 + RAK13702, other devices and options, Class B / C in ISM2400, troubleshooting.

## 2.4 GHz LoRaWAN: single data rate option

- New option `WW_2G4_SINGLE_DATARATE` (documented in `wb_lbm_config.h`, or `-DWW_2G4_SINGLE_DATARATE` in the build flags, the macro of the vendored stack): join requests use DR0 (SF12) only and the mobile ADR profiles use DR0 only. The default is unchanged (join data rate drawn at random from DR0 - DR5). Needed for gateways with one fixed spreading factor per channel, for example the RAK5148. The join channel is still picked at random from 2403, 2425 and 2479 MHz. Not tested on hardware yet.

## AT commands: P2P frequency windows

- `AT+PFREQ`, `AT+P2P` (LoRa and FSK) accept two frequency windows, depending on the radio on the board: 150 - 960 MHz for the SX1262 and the LR2021, 2400 - 2483 MHz for the LR2021 only. Everything else returns `AT_PARAM_ERROR`. The LoRa form of `AT+P2P` only rejected a frequency of 0 before, so an SX1262 board now rejects 2.4 GHz and out of range values there as well.
- New AT bandwidth indexes for the wide 2.4 GHz bandwidths (`AT+PBW`, `<bw>` of `AT+P2P`): 10 = 203 kHz, 11 = 406 kHz, 12 = 812.5 kHz, 13 = 1000 kHz, accepted on the LR2021 only (`AT_PARAM_ERROR` on an SX1262). The indexes 0 - 9 are unchanged. The TX power limit of the AT commands (5 - 22 dBm) is unchanged: the LR2021 limits it to the range of the PA that is used, +12 dBm at 2.4 GHz.

## Example fix

- `LowPowerLoRaWAN`: the message after `lora.setADR(false)` no longer says "Failed to disable ADR". The call returns false while the stack only has the change queued, it is applied after the join.

## FSK P2P

- New FSK (GFSK) P2P mode: `WISBLOCK_MODE_FSK_P2P` / `AT+NWM=2`, `AT+PBR`, `AT+PFDEV`, FSK `AT+PBW`/`AT+PPL`, example `BasicFskP2P`. Persisted config is now version 5 (older configs are converted). See Creation-Log-From-Claude-AI.md.
