#include "WisBlockLoRaFlash.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define WISBLOCK_FLASH_FILE_PREFIX "/wb_"
#define WISBLOCK_FLASH_FILE_SUFFIX ".bin"
#define WISBLOCK_NVS_NAMESPACE "wb_lora"

namespace
{
/**
 * @brief Build the file name of a data block from its key
 *
 * Builds "/wb_<key>.bin" (nRF52/RP2040) - stays well under typical LittleFS
 * filename limits since keys here are short fixed strings ("wb_cfg",
 * "wb_lbm_0".."wb_lbm_5").
 *
 * @param key Name of the block
 * @param out Receives the file name
 * @param outLen Size of the output buffer
 */
void buildFilename(const char *key, char *out, size_t outLen)
{
	snprintf(out, outLen, "%s%s%s", WISBLOCK_FLASH_FILE_PREFIX, key, WISBLOCK_FLASH_FILE_SUFFIX);
}
} // namespace

// ---------------------------------------------------------------------------
// RAK4631 / nRF52840: raw flash key/value store (WisBlockRawStore), no file system
//
// Uses 6 pages directly below the InternalFS/LittleFS area (RAK4631: 0xE7000..0xECFFF; InternalFS is
// 0xED000..0xF3FFF). That is the unused top of the application region: serial DFU and UF2 only erase the
// pages covered by the new firmware image, and a guard in init() refuses to run if a firmware ever grows
// into the area. InternalFS (e.g. BLE bonding of Bluefruit) can be used in the same sketch, it never
// touches these pages. A reset at any moment can never leave a corrupted store: see WisBlockRawStore.h.
// Build with -DWISBLOCK_FLASH_USE_LITTLEFS to get the old LittleFS backend back.
//
// SoftDevice: while it is disabled records are appended with direct NVMC writes (about 2 ms). Once it is
// enabled (Bluefruit.begin()) only the flash functions of the Adafruit core are safe to use, and these
// work on whole pages (flash_nrf5x_erase, and flash_nrf5x_write + flash_nrf5x_flush through a 4 KB page
// cache that erases and reprograms the page). The store then switches to "page mode": every changed
// write builds a CRC protected snapshot of all values in the other bank (about 130 ms, see
// WisBlockRawStore.h). Both modes share the same flash, the switch can happen at any time.
// Limit in page mode: all values together must fit into one page (4064 bytes).
// An existing LittleFS volume of an older library version is imported once on the first boot.
// ---------------------------------------------------------------------------
#if (defined(ARDUINO_ARCH_NRF52) || defined(NRF52840_XXAA)) && !defined(WISBLOCK_FLASH_USE_LITTLEFS)

#include <Arduino.h>
#include <nrf.h>
#include <nrf_sdm.h>
#include <FreeRTOS.h>
#include <semphr.h>
#include <task.h>
#include <stdlib.h>
#include "WisBlockRawStore.h"
// flash_nrf5x_* is part of the InternalFileSystem library of the Adafruit core: this include also makes
// the Arduino build system compile that library
#include <InternalFileSystem.h>
#include <flash/flash_nrf5x.h>
#ifndef WISBLOCK_FLASH_NO_MIGRATE
#include <Adafruit_LittleFS.h>
using namespace Adafruit_LittleFS_Namespace;
#endif

#ifndef WISBLOCK_FLASH_RAW_BANK_PAGES
#define WISBLOCK_FLASH_RAW_BANK_PAGES 3 // pages per bank, two banks are used
#endif
// First page of the InternalFS area (see InternalFileSystem.cpp of the Adafruit core)
#ifdef NRF52840_XXAA
#define WISBLOCK_FLASH_INTERNALFS_START 0xED000UL
#else
#define WISBLOCK_FLASH_INTERNALFS_START 0x6D000UL
#endif
#ifndef WISBLOCK_FLASH_RAW_BASE
#define WISBLOCK_FLASH_RAW_BASE (WISBLOCK_FLASH_INTERNALFS_START - 2 * WISBLOCK_FLASH_RAW_BANK_PAGES * 4096UL)
#endif

// Linker symbols to find the end of the firmware image (weak: not all linker scripts have them)
extern "C" uint32_t __etext __attribute__((weak));
extern "C" uint32_t __data_start__ __attribute__((weak));
extern "C" uint32_t __data_end__ __attribute__((weak));

namespace
{
using WisBlockRaw::Store;

const uint32_t kBase = WISBLOCK_FLASH_RAW_BASE;
const uint32_t kBankPages = WISBLOCK_FLASH_RAW_BANK_PAGES;
const uint32_t kEnd = kBase + 2 * kBankPages * 4096UL;

SemaphoreHandle_t gMutex = NULL;
bool (*gBusyCb)(void) = NULL; // returns true while a flash stall would hurt (radio window pending)
uint32_t gMaxEraseUs = 0;
uint32_t gWrites = 0, gOver10ms = 0, gOver100ms = 0, gMaxWriteUs = 0, gLastWriteUs = 0;
bool gReady = false;
uint8_t gInitAction = 0; // 0 existing store mounted, 1 blank -> formatted, 2 LittleFS data imported
uint8_t gMigratedKeys = 0;

struct Lock
{
	Lock()
	{
		if (gMutex)
		{
			xSemaphoreTake(gMutex, portMAX_DELAY);
		}
	}
	~Lock()
	{
		if (gMutex)
		{
			xSemaphoreGive(gMutex);
		}
	}
};

// --- NVMC access ----------------------------------------------------------
inline void nvmcWait()
{
	while (NRF_NVMC->READY == NVMC_READY_READY_Busy)
	{
	}
}

inline uint32_t cacheSuspend()
{
#ifdef NVMC_ICACHECNF_CACHEEN_Msk
	uint32_t v = NRF_NVMC->ICACHECNF;
	NRF_NVMC->ICACHECNF = v & ~NVMC_ICACHECNF_CACHEEN_Msk; // disabling also invalidates the cache
	return v;
#else
	return 0;
#endif
}

inline void cacheResume(uint32_t v)
{
#ifdef NVMC_ICACHECNF_CACHEEN_Msk
	NRF_NVMC->ICACHECNF = v;
#else
	(void)v;
#endif
}

void halRead(uint32_t addr, void *dst, uint32_t len, void *)
{
	memcpy(dst, (const void *)(uintptr_t)addr, len); // flash is memory mapped
}

bool sdEnabledNow()
{
	uint8_t en = 0;
	(void)sd_softdevice_is_enabled(&en);
	return en != 0;
}

bool halErasePage(uint32_t addr, void *)
{
	if (addr < kBase || addr + 4096 > kEnd || (addr & 0xFFF))
	{
		return false; // never touch anything outside of the data area
	}
	uint32_t t0 = micros();
	if (sdEnabledNow())
	{
		// SoftDevice enabled: the core's erase waits for the SoftDevice flash event (direct NVMC is not allowed)
		bool ok = flash_nrf5x_erase(addr);
		uint32_t dtSd = micros() - t0;
		if (dtSd > gMaxEraseUs)
		{
			gMaxEraseUs = dtSd;
		}
		return ok;
	}
	uint32_t c = cacheSuspend();
	NRF_NVMC->CONFIG = (NVMC_CONFIG_WEN_Een << NVMC_CONFIG_WEN_Pos);
	nvmcWait();
	NRF_NVMC->ERASEPAGE = addr;
	nvmcWait();
	NRF_NVMC->CONFIG = (NVMC_CONFIG_WEN_Ren << NVMC_CONFIG_WEN_Pos);
	nvmcWait();
	cacheResume(c);
	uint32_t dt = micros() - t0;
	if (dt > gMaxEraseUs)
	{
		gMaxEraseUs = dt;
	}
	const volatile uint32_t *p = (const volatile uint32_t *)(uintptr_t)addr;
	for (int i = 0; i < 1024; i++)
	{
		if (p[i] != 0xFFFFFFFFUL)
		{
			return false;
		}
	}
	return true;
}

bool halWriteWords(uint32_t addr, const uint32_t *src, uint32_t words, void *)
{
	if ((addr & 3) || addr < kBase || addr + words * 4 > kEnd)
	{
		return false;
	}
	if (sdEnabledNow())
	{
		return false;
	}
	uint32_t c = cacheSuspend();
	NRF_NVMC->CONFIG = (NVMC_CONFIG_WEN_Wen << NVMC_CONFIG_WEN_Pos);
	nvmcWait();
	for (uint32_t i = 0; i < words; i++)
	{
		*(volatile uint32_t *)(uintptr_t)(addr + i * 4) = src[i];
		nvmcWait();
	}
	NRF_NVMC->CONFIG = (NVMC_CONFIG_WEN_Ren << NVMC_CONFIG_WEN_Pos);
	nvmcWait();
	cacheResume(c);
	for (uint32_t i = 0; i < words; i++)
	{
		if (*(volatile uint32_t *)(uintptr_t)(addr + i * 4) != src[i])
		{
			return false;
		}
	}
	return true;
}

// --- page mode (SoftDevice enabled): whole page through the page cache of the Adafruit core ---------------
uint32_t gPageAddr = 0;

bool halPageMode(void *)
{
	return sdEnabledNow();
}

bool halPageBegin(uint32_t addr, void *)
{
	if (addr < kBase || addr + 4096 > kEnd || (addr & 0xFFF))
	{
		return false;
	}
	gPageAddr = addr;
	return true;
}

bool halPagePut(uint32_t off, const void *data, uint32_t len, void *)
{
	if (off + len > 4096)
	{
		return false;
	}
	// The store writes all 4096 bytes of the page, so the (stale) content that the cache loads is overwritten
	return (uint32_t)flash_nrf5x_write(gPageAddr + off, data, len) == len;
}

bool halPageCommit(void *)
{
	flash_nrf5x_flush(); // erase + program of the page, no result: the store verifies the bank header
	return true;
}

const WisBlockRaw::Hal gHal = {halRead, halErasePage, halWriteWords, NULL, halPageMode, halPageBegin, halPagePut, halPageCommit};
Store gStore(gHal, kBase, kBankPages);

// --- one-time import of an old LittleFS volume -------------------------------
#ifndef WISBLOCK_FLASH_NO_MIGRATE
bool hasLittleFsSignature()
{
	for (int blk = 0; blk < 2; blk++) // the root metadata pair is block 0 and 1
	{
		const uint8_t *p = (const uint8_t *)(uintptr_t)(kBase + blk * 4096UL);
		for (int i = 0; i + 8 <= 64; i++)
		{
			if (memcmp(p + i, "littlefs", 8) == 0)
			{
				return true;
			}
		}
	}
	return false;
}

struct StageItem
{
	char key[Store::kKeyMax + 1];
	uint16_t len;
	uint8_t *data;
};
const int kMaxStage = 16;

int stageLittleFs(StageItem *items)
{
	static const char *const knownKeys[] = {"wb_cfg", "wb_factory", "wb_lbm_0", "wb_lbm_1", "wb_lbm_2", "wb_lbm_3",
											"wb_lbm_4", "wb_lbm_5", "wb_pwd", "wb_pwfail", "wb_custom", "batt_trim"
#ifdef WISBLOCK_FLASH_MIGRATE_EXTRA_KEYS
											,
											WISBLOCK_FLASH_MIGRATE_EXTRA_KEYS
#endif
	};
	int count = 0;
	uint8_t *buf = (uint8_t *)malloc(Store::kDataMax);
	if (buf == NULL || !InternalFS.begin())
	{
		free(buf);
		return 0;
	}
	for (size_t k = 0; k < sizeof(knownKeys) / sizeof(knownKeys[0]) && count < kMaxStage; k++)
	{
		char filename[48];
		buildFilename(knownKeys[k], filename, sizeof(filename));
		File file(InternalFS);
		if (!file.open(filename, FILE_O_READ))
		{
			continue;
		}
		size_t n = file.read(buf, Store::kDataMax);
		file.close();
		if (n == 0 || n > Store::kDataMax)
		{
			continue;
		}
		items[count].data = (uint8_t *)malloc(n);
		if (items[count].data == NULL)
		{
			continue;
		}
		memcpy(items[count].data, buf, n);
		items[count].len = (uint16_t)n;
		strncpy(items[count].key, knownKeys[k], sizeof(items[count].key) - 1);
		items[count].key[sizeof(items[count].key) - 1] = 0;
		count++;
	}
	free(buf);
	return count;
}
#endif

/** Mount, or format (and import old data) if there is no valid store. Caller holds the lock. */
bool initLocked()
{
	if (gReady)
	{
		return true;
	}
	// Safety nets: never touch InternalFS, the bootloader or our own firmware
	if (kEnd > WISBLOCK_FLASH_INTERNALFS_START)
	{
		Serial.println("[WisBlockLoRaWAN] raw flash area overlaps InternalFS - not used");
		return false;
	}
	uint32_t bootloader = NRF_UICR->NRFFW[0];
	if (bootloader != 0xFFFFFFFFUL && kEnd > bootloader)
	{
		Serial.println("[WisBlockLoRaWAN] raw flash area overlaps the bootloader - not used");
		return false;
	}
	if (&__etext != NULL && &__data_start__ != NULL && &__data_end__ != NULL)
	{
		uint32_t imageEnd = (uint32_t)(uintptr_t)&__etext + ((uint32_t)(uintptr_t)&__data_end__ - (uint32_t)(uintptr_t)&__data_start__);
		if (imageEnd > kBase)
		{
			Serial.println("[WisBlockLoRaWAN] firmware image reaches into the raw flash area - not used");
			return false;
		}
	}

	if (gStore.mount() == Store::MOUNT_OK)
	{
		gReady = true;
		return true;
	}

#ifndef WISBLOCK_FLASH_NO_MIGRATE
	StageItem items[kMaxStage];
	int staged = 0;
	if (hasLittleFsSignature())
	{
		staged = stageLittleFs(items);
	}
#endif
	if (!gStore.format())
	{
#ifndef WISBLOCK_FLASH_NO_MIGRATE
		for (int i = 0; i < staged; i++)
		{
			free(items[i].data);
		}
#endif
		return false;
	}
	gInitAction = 1;
#ifndef WISBLOCK_FLASH_NO_MIGRATE
	for (int i = 0; i < staged; i++)
	{
		if (gStore.write(items[i].key, items[i].data, items[i].len))
		{
			gMigratedKeys++;
			// remove the old copy, otherwise a later wipe of the store would import stale data again
			char filename[48];
			buildFilename(items[i].key, filename, sizeof(filename));
			(void)InternalFS.remove(filename);
		}
		free(items[i].data);
	}
	if (staged > 0)
	{
		gInitAction = 2;
	}
#endif
	gReady = true;
	return true;
}
} // namespace

namespace WisBlockLoRaFlash
{
bool init()
{
	if (gReady)
	{
		return true;
	}
	if (gMutex == NULL && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
	{
		gMutex = xSemaphoreCreateMutex(); // first call is from setup(), before other tasks use the flash
	}
	Lock lock;
	return initLocked();
}

bool read(const char *key, uint8_t *buf, size_t len)
{
	if (!gReady && !init())
	{
		return false;
	}
	Lock lock;
	return gStore.read(key, buf, len);
}

bool write(const char *key, const uint8_t *buf, size_t len)
{
	if (!gReady && !init())
	{
		return false;
	}
	Lock lock;
	uint32_t t0 = micros();
	bool ok = gStore.write(key, buf, len);
	// With a busy callback registered compaction is moved to a quiet moment: it is done here at 75% fill
	// when the radio is idle, otherwise only when the bank is really full.
	if (ok && gBusyCb != NULL && gStore.compactionAdvisable() && !gBusyCb())
	{
		(void)gStore.compactNow();
	}
	uint32_t dt = micros() - t0;
	gWrites++;
	gLastWriteUs = dt;
	if (dt > gMaxWriteUs)
	{
		gMaxWriteUs = dt;
	}
	if (dt > 10000)
	{
		gOver10ms++;
	}
	if (dt > 100000)
	{
		gOver100ms++;
	}
	return ok;
}

bool erase(const char *key)
{
	if (!gReady && !init())
	{
		return false;
	}
	Lock lock;
	return gStore.erase(key);
}

bool rawInfo(WisBlockRaw::Info &info)
{
	Lock lock;
	gStore.getInfo(info);
	return gReady;
}

void rawEnumerate(WisBlockRaw::Store::EnumCb cb, void *ctx)
{
	Lock lock;
	gStore.enumerate(cb, ctx);
}

void setBusyCallback(bool (*cb)(void))
{
	gBusyCb = cb;
}

bool maintenance()
{
	if (!gReady)
	{
		return false;
	}
	if (gBusyCb != NULL && gBusyCb())
	{
		return true;
	}
	Lock lock;
	if (!gStore.compactionAdvisable())
	{
		return true;
	}
	return gStore.compactNow();
}

void rawStats(RawStats &st)
{
	Lock lock;
	st.writes = gWrites;
	st.writesOver10ms = gOver10ms;
	st.writesOver100ms = gOver100ms;
	st.maxWriteUs = gMaxWriteUs;
	st.lastWriteUs = gLastWriteUs;
	st.maxEraseUs = gMaxEraseUs;
}

void rawStatsReset()
{
	Lock lock;
	gWrites = gOver10ms = gOver100ms = gMaxWriteUs = gLastWriteUs = gMaxEraseUs = 0;
}

bool rawWipe()
{
	if (!gReady && !init())
	{
		return false;
	}
	Lock lock;
	return gStore.format();
}

bool rawCompact()
{
	if (!gReady && !init())
	{
		return false;
	}
	Lock lock;
	return gStore.compactNow();
}

uint8_t rawInitAction()
{
	return gInitAction;
}

uint8_t rawMigratedKeys()
{
	return gMigratedKeys;
}

uint32_t rawRegionBase()
{
	return kBase;
}

uint32_t rawRegionEnd()
{
	return kEnd;
}
} // namespace WisBlockLoRaFlash

// ---------------------------------------------------------------------------
// RAK4631 / nRF52840: Adafruit InternalFileSystem (LittleFS over internal flash)
// Legacy backend, only used with -DWISBLOCK_FLASH_USE_LITTLEFS
// ---------------------------------------------------------------------------
#elif defined(ARDUINO_ARCH_NRF52) || defined(NRF52840_XXAA)

#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include <Arduino.h>
using namespace Adafruit_LittleFS_Namespace;

namespace WisBlockLoRaFlash
{
bool init()
{
	if (!InternalFS.begin())
	{
		// Serial.println("FS begin failed");
		// Serial.flush();
		InternalFS.format();
		// FIX: format() doesn't implicitly remount the filesystem - a
		// freshly-formatted InternalFS still isn't mounted until begin() is
		// called again, so every read()/write() this boot would have
		// silently failed (File::open() on an unmounted volume just fails)
		// even though this function returned true either way. Only
		// reachable on a truly fresh/corrupted board (begin() succeeds on
		// every normal boot) - but that's exactly the first-ever AT+FACTORY
		// case this feature depends on, so worth getting right.
		if (!InternalFS.begin())
		{
			// Serial.println("FS begin failed again after format - internal flash may be faulty");
			// Serial.flush();
			return false;
		}
	}
	return true;
}

bool read(const char *key, uint8_t *buf, size_t len)
{
	char filename[32];
	buildFilename(key, filename, sizeof(filename));

	File file(InternalFS);
	if (!file.open(filename, FILE_O_READ))
	{
		// Serial.printf("Failed to open file or read %s\n", filename);
		return false;
	}
	size_t got = file.read(buf, len);
	file.close();
	return got == len;
}

bool write(const char *key, const uint8_t *buf, size_t len)
{
	char filename[32];
	buildFilename(key, filename, sizeof(filename));

	// InternalFS.remove(filename);
	File file(InternalFS);

	// Test open file and close before deleting
	if (!file.open(filename, FILE_O_READ))
	{
		// Serial.printf("File to write %s does not exist yet\n", filename);
	}
	file.close();

	InternalFS.remove(filename);

	if (!file.open(filename, FILE_O_WRITE))
	{
		// Serial.printf("Saving to flash failed, can't open file\n");
		return false;
	}
	size_t wrote = file.write(buf, len);
	file.close();
	// Serial.printf("Saving to flash expected %d written %d\n", len, wrote);
	return wrote == len;
}

bool erase(const char *key)
{
	char filename[32];
	buildFilename(key, filename, sizeof(filename));
	return InternalFS.remove(filename);
}
} // namespace WisBlockLoRaFlash

// ---------------------------------------------------------------------------
// RAK3312 / ESP32-S3: Preferences (NVS)
// ---------------------------------------------------------------------------
#elif defined(ARDUINO_ARCH_ESP32)

#include <Preferences.h>
static Preferences prefs;

namespace WisBlockLoRaFlash
{
bool init()
{
	return true; // Preferences opens per-transaction below.
}

bool read(const char *key, uint8_t *buf, size_t len)
{
	// FIX: calling getBytes() directly on a key that doesn't exist yet is
	// functionally fine (returns 0, so this correctly returns false below)
	// but the ESP32 Arduino core's Preferences library logs a scary-looking
	// "[E][Preferences.cpp] getBytesLength(): nvs_get_blob len fail: ...
	// NOT_FOUND" for every single miss, regardless of whether the caller
	// treats a miss as expected. Every key this library reads is
	// legitimately absent on a truly fresh board (wb_cfg before the first
	// saveConfig(), wb_lbm_crash/wb_lbm_crash_flag before LBM's very first
	// crash-status check, wb_lbm_0.. before the first LBM context store) -
	// and LBM's own crash-status HAL callbacks in particular get called
	// many times during a single smtc_modem_init() (once per internal
	// service that checks for a stored crash on bring-up), so a fresh
	// board could log dozens of these for something that was never
	// actually an error. isKey() checks NVS's own key-presence flag
	// without triggering that log path at all - same functional result
	// (false on a genuine miss), silent about it.
	prefs.begin(WISBLOCK_NVS_NAMESPACE, true /* read-only */);
	if (!prefs.isKey(key))
	{
		prefs.end();
		return false;
	}
	size_t got = prefs.getBytes(key, buf, len);
	prefs.end();
	return got == len;
}

bool write(const char *key, const uint8_t *buf, size_t len)
{
	prefs.begin(WISBLOCK_NVS_NAMESPACE, false);
	size_t wrote = prefs.putBytes(key, buf, len);
	prefs.end();
	return wrote == len;
}

bool erase(const char *key)
{
	prefs.begin(WISBLOCK_NVS_NAMESPACE, false);
	bool ok = prefs.remove(key);
	prefs.end();
	return ok;
}
} // namespace WisBlockLoRaFlash

// ---------------------------------------------------------------------------
// RAK11310 / RP2040: LittleFS (arduino-pico core)
// ---------------------------------------------------------------------------
#elif defined(ARDUINO_ARCH_RP2040)

#include <LittleFS.h>
#include <Arduino.h>

// Arduino-Pico: LittleFS must not be used from several tasks at once (see the FreeRTOS chapter of
// the core documentation). Flash access happens from the LBM task, the FreeRTOS timer task, the AT
// task and loop(), so every call is serialized with a mutex when FreeRTOS SMP is enabled.
// The file system needs flash space: select a flash size with a file system (Arduino IDE: Tools ->
// Flash Size, e.g. "2MB (Sketch: 1MB, FS: 1MB)"; PlatformIO: board_build.filesystem_size = 0.5m).
#if defined(__FREERTOS)
#include <FreeRTOS.h>
#include <semphr.h>
namespace
{
SemaphoreHandle_t fsMutex = NULL;
struct FsLock
{
	FsLock()
	{
		if (fsMutex)
		{
			xSemaphoreTakeRecursive(fsMutex, portMAX_DELAY);
		}
	}
	~FsLock()
	{
		if (fsMutex)
		{
			xSemaphoreGiveRecursive(fsMutex);
		}
	}
};
} // namespace
#else
namespace
{
struct FsLock
{
	FsLock() {}
};
} // namespace
#endif

namespace WisBlockLoRaFlash
{
bool init()
{
#if defined(__FREERTOS)
	if (fsMutex == NULL && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
	{
		fsMutex = xSemaphoreCreateRecursiveMutex(); // first call is from setup(), before other tasks use flash
	}
#endif
	FsLock lock;
	static bool warned = false;
	bool ok = LittleFS.begin();
	if (!ok && !warned)
	{
		warned = true;
		Serial.println("[WisBlockLoRaWAN] LittleFS mount failed - settings and LoRaWAN session are NOT saved. Select a flash size with a file system.");
	}
	return ok;
}

bool read(const char *key, uint8_t *buf, size_t len)
{
	FsLock lock;
	char filename[32];
	buildFilename(key, filename, sizeof(filename));

	File file = LittleFS.open(filename, "r");
	if (!file)
	{
		return false;
	}
	size_t got = file.read(buf, len);
	file.close();
	return got == len;
}

bool write(const char *key, const uint8_t *buf, size_t len)
{
	FsLock lock;
	char filename[32];
	buildFilename(key, filename, sizeof(filename));

	File file = LittleFS.open(filename, "w");
	if (!file)
	{
		return false;
	}
	size_t wrote = file.write(buf, len);
	file.close();
	return wrote == len;
}

bool erase(const char *key)
{
	FsLock lock;
	char filename[32];
	buildFilename(key, filename, sizeof(filename));
	return LittleFS.remove(filename);
}
} // namespace WisBlockLoRaFlash

#else
#error "WisBlockLoRaWAN: no flash backend for this architecture"
#endif
