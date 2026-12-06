/**
 * @file WisBlockRawStore.h
 * @brief Power-fail-safe key/value store for raw NOR flash (no file system)
 *
 * Hardware independent core of the nRF52 backend of WisBlockLoRaFlash. All flash access goes through
 * the small Hal struct, so the same code runs on the MCU (NVMC) and in the host fault-injection test
 * (tests/host/test_rawstore.cpp).
 *
 * Layout: two banks of N pages. One bank is active. A bank starts with a 16 byte header
 * {magic, generation, ~generation, commit}. The commit word is written LAST, so a bank is only
 * valid if it was written completely.
 * After the header the bank is an append-only log of records:
 *   w0  record magic                       (written LAST of all words of the record)
 *   w1  keyLen | flags<<8 | dataLen<<16    (flags bit0 = tombstone / erased key)
 *   w2  CRC32 over w1 (4 bytes LE), key bytes, data bytes
 *   key bytes (padded to 4), data bytes (padded to 4)
 * A write appends one record (a few ms). Only when the bank is full the live records are copied into
 * the other bank (3 page erases, on the inactive bank) and the new bank is committed.
 *
 * Page mode: when the platform cannot program single words (nRF52 with enabled SoftDevice: only whole
 * page erase+program through a page cache is available) every changed write builds a complete snapshot
 * (all live records + the new one) in page 0 of the OTHER bank with one whole-page program. The snapshot
 * is protected by a CRC in the bank header, so a torn page program is simply an invalid bank, while the
 * current bank stays untouched and valid. A snapshot bank can be appended to afterwards (in its page 0).
 * Both modes work on the same flash and may be mixed at any time; mount() takes the newest valid bank.
 *
 * At any power loss the result is either the old or the new value of a key, never a mix.
 * Re-writing identical data does not touch the flash at all.
 */
#ifndef WISBLOCK_RAW_STORE_H
#define WISBLOCK_RAW_STORE_H

#include <stddef.h>
#include <stdint.h>

namespace WisBlockRaw
{
/** Flash access functions. Reads must work on any alignment, writes are 32 bit words that were erased before. */
struct Hal
{
	void (*read)(uint32_t addr, void *dst, uint32_t len, void *ctx);
	bool (*erasePage)(uint32_t addr, void *ctx);
	bool (*writeWords)(uint32_t addr, const uint32_t *src, uint32_t words, void *ctx);
	void *ctx;
	// Optional page mode (all four or none). pageMode() returns true if single words must NOT be written
	// now. pageBegin/pagePut/pageCommit write one complete 4096 byte page (erase + program, not atomic).
	bool (*pageMode)(void *ctx);
	bool (*pageBegin)(uint32_t addr, void *ctx);
	bool (*pagePut)(uint32_t offset, const void *data, uint32_t len, void *ctx);
	bool (*pageCommit)(void *ctx);
};

/** Status of the store, for diagnostics */
struct Info
{
	uint32_t base;			  // first byte of bank 0
	uint32_t bankBytes;		  // size of one bank
	int activeBank;			  // 0 or 1, -1 if not mounted
	bool bankValid[2];		  // header + commit word valid
	uint32_t bankGen[2];	  // generation of the bank (only meaningful if valid)
	uint32_t usedBytes;		  // log bytes used in the active bank (including dead records and junk)
	uint32_t capacityBytes;	  // log bytes available in a bank
	uint32_t liveBytes;		  // bytes of the live records
	uint32_t liveLimitBytes;  // maximum for liveBytes (one page minus header), free space = liveLimitBytes - liveBytes
	uint32_t keyCount;		  // number of live keys
	uint32_t compactions;	  // compactions since boot
	uint32_t tornRecords;	  // records with record magic but bad CRC found by the last scan
	uint32_t junkWords;		  // non-erased words outside valid records found by the last scan
	uint32_t keyOverflow;	  // keys that did not fit into the index
	bool activeSnapshot;	  // the active bank was written as a page snapshot (page mode)
	uint32_t snapshots;		  // page mode snapshots written since boot
};

class Store
{
public:
	static const uint32_t kPageSize = 4096;
	static const uint32_t kKeyMax = 23;	  // characters
	static const uint32_t kDataMax = 1024; // bytes per value
	static const uint32_t kMaxKeys = 24;
	// All live records together (12 bytes header + padded key + padded value each) must fit into one page,
	// i.e. 4064 bytes. write() refuses a value that would exceed this, in every mode.

	enum MountResult
	{
		MOUNT_OK = 0,
		MOUNT_BLANK = 1 // no valid bank: call format()
	};

	Store(const Hal &hal, uint32_t base, uint32_t pagesPerBank);

	/** Find the active bank and build the key index */
	MountResult mount();
	/** Erase both banks and start an empty store */
	bool format();

	/** @return true if the key exists and holds at least len bytes, the first len bytes are returned */
	bool read(const char *key, uint8_t *buf, size_t len);
	/** Store a value. No flash access if the identical value is already stored. */
	bool write(const char *key, const uint8_t *buf, size_t len);
	/** Remove a key @return true if the key existed */
	bool erase(const char *key);
	/** @return size of the stored value or -1 */
	int size(const char *key) const;
	/** Force a compaction / new snapshot (copy of the live records to the other bank) */
	bool compactNow();
	/** @return true if the active bank is at least 75% full, a good moment to call compactNow() */
	bool compactionAdvisable() const;

	void getInfo(Info &info) const;
	typedef void (*EnumCb)(const char *key, uint16_t len, uint32_t valueCrc, void *ctx);
	void enumerate(EnumCb cb, void *ctx) const;

	static uint32_t crc32Update(uint32_t crc, const uint8_t *data, size_t len);

private:
	struct Rec
	{
		uint32_t addr;
		uint32_t dataAddr;
		uint16_t keyLen;
		uint16_t dataLen;
		uint8_t flags;
		uint16_t words;
		char key[kKeyMax + 1];
	};
	struct Entry
	{
		bool used;
		char key[kKeyMax + 1];
		uint32_t addr;
		uint32_t dataAddr;
		uint16_t len;
		uint16_t words;
	};

	Hal _hal;
	uint32_t _base;
	uint32_t _pages;
	uint32_t _bankBytes;
	bool _mounted;
	bool _snapActive;
	uint32_t _snapshots;
	int _active;
	uint32_t _gen;
	uint32_t _writePos;
	uint32_t _compactions;
	uint32_t _torn;
	uint32_t _junk;
	uint32_t _overflow;
	Entry _idx[kMaxKeys];

	uint32_t bankAddr(int b) const { return _base + (uint32_t)b * _bankBytes; }
	uint32_t readWord(uint32_t addr) const;
	uint32_t crcOfFlash(uint32_t addr, uint32_t len, uint32_t crc) const;
	bool bankHeader(int b, uint32_t &gen, bool *snap = NULL) const;
	bool pageMode() const;
	uint32_t activeEnd() const;
	struct SnapSink
	{
		bool write;
		uint32_t off;
		uint32_t crc;
	};
	bool sinkPut(SnapSink &k, const void *d, uint32_t n);
	bool snapshot(const char *key, const uint8_t *data, uint32_t len, int mode, int forceTarget); // mode 0 none, 1 write, 2 tombstone
	bool parseRecord(uint32_t addr, uint32_t end, Rec &r) const;
	void scanBank(int b);
	int findKey(const char *key) const;
	int freeSlot() const;
	void indexApply(const Rec &r);
	bool eraseBank(int b);
	bool programBytes(uint32_t &p, const uint8_t *src, uint32_t n);
	bool appendRecord(uint32_t addr, uint32_t end, const char *key, const uint8_t *data, uint32_t len, bool tomb, Rec &out);
	bool copyWords(uint32_t src, uint32_t dst, uint32_t words);
	bool compact(const char *key, const uint8_t *data, uint32_t len, int mode); // mode 0 none, 1 write, 2 tombstone
	static uint32_t recWords(uint32_t keyLen, uint32_t dataLen);
};
} // namespace WisBlockRaw

#endif // WISBLOCK_RAW_STORE_H
