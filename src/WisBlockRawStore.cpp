#include "WisBlockRawStore.h"
#include <string.h>

namespace WisBlockRaw
{
namespace
{
const uint32_t kRecMagic = 0x57425243UL;	// 'WBRC'
const uint32_t kBankMagic = 0x57424B31UL;	// 'WBK1'
const uint32_t kBankCommit = 0xC0FFEE01UL;
const uint32_t kSnapKind = 0x534E4150UL;	// 'SNAP'
const uint32_t kHeaderBytes = 32;
const uint32_t kRecHeaderBytes = 12;
const uint32_t kErased = 0xFFFFFFFFUL;

inline uint32_t pad4(uint32_t n)
{
	return (n + 3) & ~3u;
}
} // namespace

uint32_t Store::crc32Update(uint32_t crc, const uint8_t *data, size_t len)
{
	crc = ~crc;
	for (size_t i = 0; i < len; i++)
	{
		crc ^= data[i];
		for (int k = 0; k < 8; k++)
		{
			crc = (crc >> 1) ^ (0xEDB88320UL & (0 - (crc & 1)));
		}
	}
	return ~crc;
}

uint32_t Store::recWords(uint32_t keyLen, uint32_t dataLen)
{
	return (kRecHeaderBytes + pad4(keyLen) + pad4(dataLen)) / 4;
}

Store::Store(const Hal &hal, uint32_t base, uint32_t pagesPerBank)
	: _hal(hal), _base(base), _pages(pagesPerBank), _bankBytes(pagesPerBank * kPageSize), _mounted(false), _snapActive(false), _snapshots(0),
	  _active(-1), _gen(0),
	  _writePos(0), _compactions(0), _torn(0), _junk(0), _overflow(0)
{
	memset(_idx, 0, sizeof(_idx));
}

uint32_t Store::readWord(uint32_t addr) const
{
	uint32_t w;
	_hal.read(addr, &w, 4, _hal.ctx);
	return w;
}

uint32_t Store::crcOfFlash(uint32_t addr, uint32_t len, uint32_t crc) const
{
	uint8_t tmp[32];
	while (len)
	{
		uint32_t n = len > sizeof(tmp) ? sizeof(tmp) : len;
		_hal.read(addr, tmp, n, _hal.ctx);
		crc = crc32Update(crc, tmp, n);
		addr += n;
		len -= n;
	}
	return crc;
}

bool Store::bankHeader(int b, uint32_t &gen, bool *snap) const
{
	uint32_t h[8];
	_hal.read(bankAddr(b), h, sizeof(h), _hal.ctx);
	if (h[0] != kBankMagic || h[2] != ~h[1] || h[3] != kBankCommit)
	{
		return false;
	}
	bool isSnap = false;
	if (h[4] == kErased)
	{
		// log bank: the commit word was written after the copy
	}
	else if (h[4] == kSnapKind)
	{
		// page snapshot: the CRC over the records is what makes the bank valid
		uint32_t len = h[5];
		if (len > kPageSize - kHeaderBytes || (len & 3) || crcOfFlash(bankAddr(b) + kHeaderBytes, len, 0) != h[6])
		{
			return false;
		}
		isSnap = true;
	}
	else
	{
		return false;
	}
	gen = h[1];
	if (snap)
	{
		*snap = isSnap;
	}
	return true;
}

bool Store::pageMode() const
{
	return _hal.pageMode != NULL && _hal.pageMode(_hal.ctx);
}

uint32_t Store::activeEnd() const
{
	return bankAddr(_active) + (_snapActive ? kPageSize : _bankBytes);
}

bool Store::parseRecord(uint32_t addr, uint32_t end, Rec &r) const
{
	if (addr + kRecHeaderBytes > end)
	{
		return false;
	}
	uint32_t hdr[3];
	_hal.read(addr, hdr, sizeof(hdr), _hal.ctx);
	if (hdr[0] != kRecMagic)
	{
		return false;
	}
	uint32_t w1 = hdr[1];
	r.keyLen = (uint16_t)(w1 & 0xFF);
	r.flags = (uint8_t)((w1 >> 8) & 0xFF);
	r.dataLen = (uint16_t)(w1 >> 16);
	if (r.keyLen == 0 || r.keyLen > kKeyMax || (r.flags & ~1u) || r.dataLen > kDataMax || ((r.flags & 1) && r.dataLen))
	{
		return false;
	}
	r.words = (uint16_t)recWords(r.keyLen, r.dataLen);
	if (addr + (uint32_t)r.words * 4 > end)
	{
		return false;
	}
	uint8_t hb[4] = {(uint8_t)w1, (uint8_t)(w1 >> 8), (uint8_t)(w1 >> 16), (uint8_t)(w1 >> 24)};
	uint32_t crc = crc32Update(0, hb, 4);
	crc = crcOfFlash(addr + kRecHeaderBytes, r.keyLen, crc);
	r.dataAddr = addr + kRecHeaderBytes + pad4(r.keyLen);
	crc = crcOfFlash(r.dataAddr, r.dataLen, crc);
	if (crc != hdr[2])
	{
		return false;
	}
	_hal.read(addr + kRecHeaderBytes, r.key, r.keyLen, _hal.ctx);
	r.key[r.keyLen] = 0;
	r.addr = addr;
	return true;
}

int Store::findKey(const char *key) const
{
	for (uint32_t i = 0; i < kMaxKeys; i++)
	{
		if (_idx[i].used && strcmp(_idx[i].key, key) == 0)
		{
			return (int)i;
		}
	}
	return -1;
}

int Store::freeSlot() const
{
	for (uint32_t i = 0; i < kMaxKeys; i++)
	{
		if (!_idx[i].used)
		{
			return (int)i;
		}
	}
	return -1;
}

void Store::indexApply(const Rec &r)
{
	int i = findKey(r.key);
	if (r.flags & 1)
	{
		if (i >= 0)
		{
			_idx[i].used = false;
		}
		return;
	}
	if (i < 0)
	{
		i = freeSlot();
		if (i < 0)
		{
			_overflow++;
			return;
		}
		strcpy(_idx[i].key, r.key);
		_idx[i].used = true;
	}
	_idx[i].addr = r.addr;
	_idx[i].dataAddr = r.dataAddr;
	_idx[i].len = r.dataLen;
	_idx[i].words = r.words;
}

void Store::scanBank(int b)
{
	memset(_idx, 0, sizeof(_idx));
	_torn = 0;
	_junk = 0;
	_overflow = 0;
	uint32_t start = bankAddr(b) + kHeaderBytes;
	uint32_t end = bankAddr(b) + (_snapActive ? kPageSize : _bankBytes);
	uint32_t endValid = start;
	uint32_t lastNonErased = start;
	for (uint32_t a = start; a < end; a += 4)
	{
		uint32_t w = readWord(a);
		if (w == kErased)
		{
			continue;
		}
		Rec r;
		if (w == kRecMagic && parseRecord(a, end, r))
		{
			indexApply(r);
			a += (uint32_t)r.words * 4 - 4;
			endValid = a + 4;
			continue;
		}
		if (w == kRecMagic)
		{
			_torn++;
		}
		else
		{
			_junk++;
		}
		lastNonErased = a + 4;
	}
	// Append behind everything that is not erased. A word that reads erased but was cut off in the middle
	// of a program is harmless: it is only ever programmed once more and the CRC covers it.
	_writePos = endValid > lastNonErased ? endValid : lastNonErased;
}

Store::MountResult Store::mount()
{
	uint32_t g[2] = {0, 0};
	bool sn[2] = {false, false};
	bool v[2] = {bankHeader(0, g[0], &sn[0]), bankHeader(1, g[1], &sn[1])};
	_mounted = false;
	_active = -1;
	memset(_idx, 0, sizeof(_idx));
	if (!v[0] && !v[1])
	{
		return MOUNT_BLANK;
	}
	int a;
	if (v[0] && v[1])
	{
		a = ((int32_t)(g[1] - g[0]) > 0) ? 1 : 0;
	}
	else
	{
		a = v[0] ? 0 : 1;
	}
	_active = a;
	_gen = g[a];
	_snapActive = sn[a];
	scanBank(a);
	_mounted = true;
	return MOUNT_OK;
}

bool Store::eraseBank(int b)
{
	for (uint32_t p = 0; p < _pages; p++)
	{
		if (!_hal.erasePage(bankAddr(b) + p * kPageSize, _hal.ctx))
		{
			return false;
		}
	}
	return true;
}

bool Store::format()
{
	_mounted = false;
	bool pm = pageMode();
	if (!eraseBank(0) || !eraseBank(1))
	{
		return false;
	}
	memset(_idx, 0, sizeof(_idx));
	_torn = _junk = _overflow = 0;
	_snapActive = false;
	if (pm)
	{
		_active = 1; // snapshot() writes into the other bank, which is bank 0
		_gen = 0;
		_mounted = true;
		if (!snapshot(NULL, NULL, 0, 0, 0))
		{
			_mounted = false;
			return false;
		}
		return true;
	}
	uint32_t h[4] = {kBankMagic, 1u, ~1u, kBankCommit};
	if (!_hal.writeWords(bankAddr(0), h, 4, _hal.ctx))
	{
		return false;
	}
	_active = 0;
	_gen = 1;
	_writePos = bankAddr(0) + kHeaderBytes;
	_mounted = true;
	return true;
}

bool Store::programBytes(uint32_t &p, const uint8_t *src, uint32_t n)
{
	uint32_t buf[16];
	while (n)
	{
		uint32_t chunk = n > 64 ? 64 : n;
		uint32_t words = (chunk + 3) / 4;
		memset(buf, 0, sizeof(buf));
		memcpy(buf, src, chunk);
		if (!_hal.writeWords(p, buf, words, _hal.ctx))
		{
			return false;
		}
		p += words * 4;
		src += chunk;
		n -= chunk;
	}
	return true;
}

bool Store::appendRecord(uint32_t addr, uint32_t end, const char *key, const uint8_t *data, uint32_t len, bool tomb, Rec &out)
{
	uint32_t klen = (uint32_t)strlen(key);
	uint32_t w1 = klen | ((tomb ? 1UL : 0UL) << 8) | (len << 16);
	uint8_t hb[4] = {(uint8_t)w1, (uint8_t)(w1 >> 8), (uint8_t)(w1 >> 16), (uint8_t)(w1 >> 24)};
	uint32_t crc = crc32Update(0, hb, 4);
	crc = crc32Update(crc, (const uint8_t *)key, klen);
	if (len)
	{
		crc = crc32Update(crc, data, len);
	}
	uint32_t p = addr + kRecHeaderBytes;
	if (!programBytes(p, (const uint8_t *)key, klen) || (len && !programBytes(p, data, len)))
	{
		return false;
	}
	uint32_t h[2] = {w1, crc};
	uint32_t m = kRecMagic;
	// The record magic goes in last: without it the scan ignores the record, with it the record is complete.
	if (!_hal.writeWords(addr + 4, h, 2, _hal.ctx) || !_hal.writeWords(addr, &m, 1, _hal.ctx))
	{
		return false;
	}
	return parseRecord(addr, end, out);
}

bool Store::copyWords(uint32_t src, uint32_t dst, uint32_t words)
{
	uint32_t buf[16];
	while (words)
	{
		uint32_t n = words > 16 ? 16 : words;
		_hal.read(src, buf, n * 4, _hal.ctx);
		if (!_hal.writeWords(dst, buf, n, _hal.ctx))
		{
			return false;
		}
		src += n * 4;
		dst += n * 4;
		words -= n;
	}
	return true;
}

bool Store::compact(const char *key, const uint8_t *data, uint32_t len, int mode)
{
	uint32_t newWords = (mode == 1) ? recWords((uint32_t)strlen(key), len) : 0;
	uint32_t need = newWords;
	for (uint32_t i = 0; i < kMaxKeys; i++)
	{
		if (_idx[i].used && !(key && strcmp(_idx[i].key, key) == 0))
		{
			need += _idx[i].words;
		}
	}
	if (need > _bankBytes / 4 - kHeaderBytes / 4)
	{
		return false; // would not fit, nothing was touched
	}
	int t = 1 - _active;
	uint32_t ta = bankAddr(t);
	uint32_t gen = _gen + 1;
	if (!eraseBank(t))
	{
		return false;
	}
	uint32_t h[3] = {kBankMagic, gen, ~gen}; // commit word follows when everything is copied
	if (!_hal.writeWords(ta, h, 3, _hal.ctx))
	{
		return false;
	}
	uint32_t dst = ta + kHeaderBytes;
	for (uint32_t i = 0; i < kMaxKeys; i++)
	{
		if (_idx[i].used && !(key && strcmp(_idx[i].key, key) == 0))
		{
			if (!copyWords(_idx[i].addr, dst, _idx[i].words))
			{
				return false;
			}
			dst += (uint32_t)_idx[i].words * 4;
		}
	}
	if (mode == 1)
	{
		Rec r;
		if (!appendRecord(dst, ta + _bankBytes, key, data, len, false, r))
		{
			return false;
		}
	}
	uint32_t commit = kBankCommit;
	if (!_hal.writeWords(ta + 12, &commit, 1, _hal.ctx))
	{
		return false;
	}
	_active = t;
	_gen = gen;
	_snapActive = false;
	scanBank(t);
	_compactions++;
	return true;
}

bool Store::sinkPut(SnapSink &k, const void *d, uint32_t n)
{
	bool ok = true;
	if (k.write)
	{
		ok = _hal.pagePut(k.off, d, n, _hal.ctx);
	}
	else
	{
		k.crc = crc32Update(k.crc, (const uint8_t *)d, n);
	}
	k.off += n;
	return ok;
}

bool Store::snapshot(const char *key, const uint8_t *data, uint32_t len, int mode, int forceTarget)
{
	if (!_hal.pageBegin || !_hal.pagePut || !_hal.pageCommit)
	{
		return false;
	}
	uint32_t klen = key ? (uint32_t)strlen(key) : 0;
	uint32_t snapBytes = (mode == 1) ? recWords(klen, len) * 4 : 0;
	for (uint32_t i = 0; i < kMaxKeys; i++)
	{
		if (_idx[i].used && !(key && strcmp(_idx[i].key, key) == 0))
		{
			snapBytes += (uint32_t)_idx[i].words * 4;
		}
	}
	if (snapBytes > kPageSize - kHeaderBytes)
	{
		return false; // does not fit into one page, nothing was touched
	}
	int t = forceTarget >= 0 ? forceTarget : 1 - _active;
	uint32_t ta = bankAddr(t);
	uint32_t gen = _gen + 1;
	uint32_t crc = 0;
	for (int pass = 0; pass < 2; pass++)
	{
		SnapSink k;
		k.write = (pass == 1);
		k.off = kHeaderBytes;
		k.crc = 0;
		if (k.write)
		{
			uint32_t h[8] = {kBankMagic, gen, ~gen, kBankCommit, kSnapKind, snapBytes, crc, 0};
			if (!_hal.pageBegin(ta, _hal.ctx) || !_hal.pagePut(0, h, sizeof(h), _hal.ctx))
			{
				return false;
			}
		}
		uint8_t buf[64];
		for (uint32_t i = 0; i < kMaxKeys; i++)
		{
			if (_idx[i].used && !(key && strcmp(_idx[i].key, key) == 0))
			{
				uint32_t total = (uint32_t)_idx[i].words * 4;
				for (uint32_t off = 0; off < total; off += sizeof(buf))
				{
					uint32_t n = (total - off) > sizeof(buf) ? (uint32_t)sizeof(buf) : (total - off);
					_hal.read(_idx[i].addr + off, buf, n, _hal.ctx);
					if (!sinkPut(k, buf, n))
					{
						return false;
					}
				}
			}
		}
		if (mode == 1)
		{
			uint32_t w1 = klen | (len << 16);
			uint8_t hb[4] = {(uint8_t)w1, (uint8_t)(w1 >> 8), (uint8_t)(w1 >> 16), (uint8_t)(w1 >> 24)};
			uint32_t rc = crc32Update(0, hb, 4);
			rc = crc32Update(rc, (const uint8_t *)key, klen);
			if (len)
			{
				rc = crc32Update(rc, data, len);
			}
			uint32_t hdr[3] = {kRecMagic, w1, rc};
			uint8_t kb[kKeyMax + 1];
			memset(kb, 0, sizeof(kb));
			memcpy(kb, key, klen);
			if (!sinkPut(k, hdr, 12) || !sinkPut(k, kb, pad4(klen)))
			{
				return false;
			}
			for (uint32_t off = 0; off < len; off += sizeof(buf))
			{
				uint32_t n = (len - off) > sizeof(buf) ? (uint32_t)sizeof(buf) : (len - off);
				memset(buf, 0, sizeof(buf));
				memcpy(buf, data + off, n);
				if (!sinkPut(k, buf, pad4(n)))
				{
					return false;
				}
			}
		}
		if (k.write)
		{
			memset(buf, 0xFF, sizeof(buf));
			for (uint32_t pos = k.off; pos < kPageSize;)
			{
				uint32_t n = (kPageSize - pos) > sizeof(buf) ? (uint32_t)sizeof(buf) : (kPageSize - pos);
				if (!_hal.pagePut(pos, buf, n, _hal.ctx))
				{
					return false;
				}
				pos += n;
			}
			if (!_hal.pageCommit(_hal.ctx))
			{
				return false;
			}
		}
		else
		{
			crc = k.crc;
		}
	}
	// pageCommit cannot report a failed program: check what really is in the flash
	uint32_t g;
	bool isSnap = false;
	if (!bankHeader(t, g, &isSnap) || g != gen || !isSnap)
	{
		return false;
	}
	_active = t;
	_gen = gen;
	_snapActive = true;
	scanBank(t);
	_snapshots++;
	return true;
}

bool Store::compactNow()
{
	if (!_mounted)
	{
		return false;
	}
	return pageMode() ? snapshot(NULL, NULL, 0, 0, -1) : compact(NULL, NULL, 0, 0);
}

bool Store::compactionAdvisable() const
{
	if (!_mounted)
	{
		return false;
	}
	uint32_t cap = activeEnd() - (bankAddr(_active) + kHeaderBytes);
	return (_writePos - (bankAddr(_active) + kHeaderBytes)) * 4 >= cap * 3;
}

bool Store::read(const char *key, uint8_t *buf, size_t len)
{
	if (!_mounted)
	{
		return false;
	}
	int i = findKey(key);
	if (i < 0 || _idx[i].len < len)
	{
		return false;
	}
	if (len)
	{
		_hal.read(_idx[i].dataAddr, buf, (uint32_t)len, _hal.ctx);
	}
	return true;
}

int Store::size(const char *key) const
{
	int i = findKey(key);
	return i < 0 ? -1 : (int)_idx[i].len;
}

bool Store::write(const char *key, const uint8_t *buf, size_t len)
{
	if (!_mounted || !key || strlen(key) == 0 || strlen(key) > kKeyMax || len > kDataMax)
	{
		return false;
	}
	int i = findKey(key);
	if (i >= 0 && _idx[i].len == len)
	{
		// identical content: nothing to do, saves wear and the vulnerable time window
		uint8_t tmp[32];
		uint32_t off = 0;
		bool same = true;
		while (same && off < len)
		{
			uint32_t n = (len - off) > sizeof(tmp) ? sizeof(tmp) : (uint32_t)(len - off);
			_hal.read(_idx[i].dataAddr + off, tmp, n, _hal.ctx);
			same = memcmp(tmp, buf + off, n) == 0;
			off += n;
		}
		if (same)
		{
			return true;
		}
	}
	if (i < 0 && freeSlot() < 0)
	{
		return false;
	}
	// All live records must always fit into one page, in every mode: otherwise enabling the SoftDevice
	// (page mode) later would make the store impossible to write or even to shrink.
	uint32_t live = recWords((uint32_t)strlen(key), (uint32_t)len) * 4;
	for (uint32_t j = 0; j < kMaxKeys; j++)
	{
		if (_idx[j].used && strcmp(_idx[j].key, key) != 0)
		{
			live += (uint32_t)_idx[j].words * 4;
		}
	}
	if (live > kPageSize - kHeaderBytes)
	{
		return false;
	}
	if (pageMode())
	{
		return snapshot(key, buf, (uint32_t)len, 1, -1);
	}
	uint32_t end = activeEnd();
	uint32_t words = recWords((uint32_t)strlen(key), (uint32_t)len);
	if (_writePos + words * 4 <= end)
	{
		Rec r;
		uint32_t at = _writePos;
		_writePos += words * 4; // burnt in any case, even if the program fails half way
		if (appendRecord(at, end, key, buf, (uint32_t)len, false, r))
		{
			indexApply(r);
			return true;
		}
	}
	return compact(key, buf, (uint32_t)len, 1);
}

bool Store::erase(const char *key)
{
	if (!_mounted || findKey(key) < 0)
	{
		return false;
	}
	if (pageMode())
	{
		return snapshot(key, NULL, 0, 2, -1);
	}
	uint32_t end = activeEnd();
	uint32_t words = recWords((uint32_t)strlen(key), 0);
	if (_writePos + words * 4 <= end)
	{
		Rec r;
		uint32_t at = _writePos;
		_writePos += words * 4;
		if (appendRecord(at, end, key, NULL, 0, true, r))
		{
			indexApply(r);
			return true;
		}
	}
	return compact(key, NULL, 0, 2);
}

void Store::getInfo(Info &info) const
{
	memset(&info, 0, sizeof(info));
	info.base = _base;
	info.bankBytes = _bankBytes;
	info.activeBank = _mounted ? _active : -1;
	for (int b = 0; b < 2; b++)
	{
		info.bankValid[b] = bankHeader(b, info.bankGen[b]);
	}
	info.capacityBytes = (_mounted && _snapActive ? kPageSize : _bankBytes) - kHeaderBytes;
	info.activeSnapshot = _mounted && _snapActive;
	info.liveLimitBytes = kPageSize - kHeaderBytes;
	info.snapshots = _snapshots;
	if (_mounted)
	{
		info.usedBytes = _writePos - (bankAddr(_active) + kHeaderBytes);
		for (uint32_t i = 0; i < kMaxKeys; i++)
		{
			if (_idx[i].used)
			{
				info.keyCount++;
				info.liveBytes += (uint32_t)_idx[i].words * 4;
			}
		}
	}
	info.compactions = _compactions;
	info.tornRecords = _torn;
	info.junkWords = _junk;
	info.keyOverflow = _overflow;
}

void Store::enumerate(EnumCb cb, void *ctx) const
{
	for (uint32_t i = 0; i < kMaxKeys; i++)
	{
		if (_idx[i].used)
		{
			cb(_idx[i].key, _idx[i].len, crcOfFlash(_idx[i].dataAddr, _idx[i].len, 0), ctx);
		}
	}
}
} // namespace WisBlockRaw
