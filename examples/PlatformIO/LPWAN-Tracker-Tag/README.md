# POC for a LoRaWAN based location tracker using the [WisMesh Tag](https://store.rakwireless.com/products/wismesh-tag-meshtastic-gps-lora-tracker-ip66) hardware

This application is a proof of concept to use the WisMesh Tag hardware without the Meshtastic firmware.    
It is using the [WisBlockLoRaWAN](https://github.com/beegee-tokyo/WisBlockLoRaWAN) library and implements functions for the GNSS location chip AT6558R-5N32, the acceleration sensor LIS2DH-12 to detect motion and the integrated buzzer and button for a simple UI.      
Functionality:
- Acquire device location with the AT6558R chip and the GNSS antenna of the WisMesh Tag
- Connect to a LoRaWAN network, supports US915, AU915, KR920, AS923/1/2/3/4, EU868, IN865 and RU864 LoRaWAN regions
- Send an uplink with the device location every 2 minutes
- Acquire location after a movement detecion by the LIS2DH chip
- The button serves as interface to send 2 types of uplinks to the network server:
   - 3 clicks => sends a service request (just and example)
   - long press => send an emergency message (just an example)
- The buzzer serves as feedback for the button usage
- AT Command interface for device setup like LoRaWAN region, device credentials, join mode, ADR, TX power, .... RUI3 compatible with some variations. Details for the AT commands can be found in the [WisBlockLoRaWAN library WIKI](https://github.com/beegee-tokyo/WisBlockLoRaWAN/wiki/AT-Commands).     

This application is kept as simple as possible and has no custom AT commands for device configuration.      

It is using the low power mode options of the WisBlockLoRaWAN library, which means that LoRaWAN events and AT commands are handled in the background by an independent task. The _**`loop`**_ is only sleeping and waiting for events that need to be handled.     
Every event is using a semaphore to wake up the _**`loop`**_.     
The location acquisition is as well handled by an independent background task.      

## IMPORTANT
The WisMesh Tag hardware is using the same Nordic nRF52840 MCU and Semtech SX1262 transceiver as the [WisBlock RAK4631 Core](https://store.rakwireless.com/products/rak4631-lpwan-node) module, but there are some differences (I2C bus) that are handled by using a separate variant definition in the PlatformIO project, see [rakwireless](./rakwireless) folder for the different variants.     

