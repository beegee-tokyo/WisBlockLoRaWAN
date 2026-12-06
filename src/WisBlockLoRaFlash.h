/**
 * @file WisBlockLoRaFlash.h
 * @brief Thin persistent-storage interface, implemented differently per MCU
 * in WisBlockLoRaFlash.cpp:
 *   - nRF52840 (RAK4631): raw flash key/value store in 6 pages below the InternalFS area (WisBlockRawStore),
 *     or Adafruit's InternalFileSystem / LittleFS with -DWISBLOCK_FLASH_USE_LITTLEFS,
 *   - ESP32-S3 (RAK3312): Preferences (NVS),
 *   - RP2040   (RAK11310): LittleFS of the Arduino-Pico core (needs a flash size with a file system).
 *
 * Named blobs, not a general filesystem: "give me back the last thing I
 * saved under this key". Used both for our own WisBlockPersistedConfig
 * (key "wb_cfg", plus a second independent copy under "wb_factory" - see
 * WisBlockLoRaWANConfig.h's wisblockConfigSaveFactory()/
 * wisblockConfigLoadFactory() - and AT+FACTORY/ATR in WisBlockLoRaAT.cpp)
 * and for LBM's own context store, which needs several independent
 * regions - one per modem_context_type_t (key "wb_lbm_<type>").
 */
#ifndef WISBLOCK_LORA_FLASH_H
#define WISBLOCK_LORA_FLASH_H

#include <stddef.h>
#include <stdint.h>

// nRF52 (RAK4631): raw flash key/value store, see WisBlockRawStore.h. Define WISBLOCK_FLASH_USE_LITTLEFS
// (build flag) to use Adafruit's InternalFS/LittleFS instead.
#if (defined(ARDUINO_ARCH_NRF52) || defined(NRF52840_XXAA)) && !defined(WISBLOCK_FLASH_USE_LITTLEFS)
#define WISBLOCK_FLASH_RAW_STORE 1
#include "WisBlockRawStore.h"
#endif

namespace WisBlockLoRaFlash
{
/**
 * @brief Initialize the flash storage
 *
 * Must be called once before read()/write(), e.g. from WisBlockLoRaWAN::begin().
 *
 * @return true if the storage is ready
 */
bool init();

/**
 * @brief Read a stored data block
 *
 * Reads up to `len` bytes into `buf`. Returns false if nothing was ever stored under `key`.
 *
 * @param key Name of the block
 * @param buf Receives the data
 * @param len Number of bytes expected
 * @return true if a block of exactly this size was read
 */
bool read(const char *key, uint8_t *buf, size_t len);

/**
 * @brief Write a data block, replacing any previous content
 *
 * Writes `len` bytes from `buf` under `key`, overwriting any previous contents.
 *
 * @param key Name of the block
 * @param buf Data to store
 * @param len Number of bytes
 * @return true if the data was written
 */
bool write(const char *key, const uint8_t *buf, size_t len);

/**
 * @brief Delete a stored data block
 *
 * Erases the blob stored under `key`.
 *
 * @param key Name of the block
 * @return true if the block was deleted
 */
bool erase(const char *key);

#ifdef WISBLOCK_FLASH_RAW_STORE
// --- Diagnostics of the raw flash store (nRF52 only), used by examples/FlashDiag ---
/** @brief Timing of write() calls, measured with micros(). A write is about 2 ms, a compaction (3 page erases) about 0.3 s. */
struct RawStats
{
	uint32_t writes;		  // write() calls since boot or reset of the statistics
	uint32_t writesOver10ms;  // calls that took longer than 10 ms
	uint32_t writesOver100ms; // calls that took longer than 100 ms (compactions)
	uint32_t maxWriteUs;	  // longest write() call
	uint32_t lastWriteUs;
	uint32_t maxEraseUs;	  // longest single page erase (the CPU is stopped for this time)
};
void rawStats(RawStats &st);
void rawStatsReset();
/**
 * @brief Register a function that returns true while a flash stall would hurt (e.g. a LoRaWAN TX/RX window
 * is pending). With it the store compacts at 75% fill when the function returns false, instead of
 * only when the bank is completely full.
 */
void setBusyCallback(bool (*cb)(void));
/** @brief Call from an idle moment: compacts if the active bank is at least 75% full. */
bool maintenance();
/** @brief Status of the store, @return true if the store is mounted */
bool rawInfo(WisBlockRaw::Info &info);
/** @brief Call cb for every stored key */
void rawEnumerate(WisBlockRaw::Store::EnumCb cb, void *ctx);
/** @brief Erase everything and start with an empty store */
bool rawWipe();
/** @brief Force a compaction (copy of the live records to the other bank) */
bool rawCompact();
/** @brief What init() did: 0 = mounted existing store, 1 = blank -> formatted, 2 = data imported from LittleFS */
uint8_t rawInitAction();
/** @brief Number of keys imported from LittleFS */
uint8_t rawMigratedKeys();
uint32_t rawRegionBase();
uint32_t rawRegionEnd();
#endif
} // namespace WisBlockLoRaFlash

#endif // WISBLOCK_LORA_FLASH_H
