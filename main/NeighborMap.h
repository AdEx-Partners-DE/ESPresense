#pragma once
// Fixed-capacity passive neighbor & static-reference-beacon radio map.
// Zero heap allocations, zero BLE fingerprint slot usage, host-testable.
// Aggregates 300-s windows into a compact JSON snapshot (~0.14 msg/s across 43 nodes).
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

class NeighborMap {
   public:
    static constexpr size_t MAX_NEIGHBORS = 48;
    static constexpr size_t MAX_REFS = 9;
    static constexpr size_t MAX_ENTRIES = MAX_NEIGHBORS + MAX_REFS;  // 48 nodes + 9 reserved ref beacons (r51..r59)
    static constexpr uint64_t WINDOW_SECS = 300;
    static constexpr uint32_t REF_KEY_FLAG = 0x80000000u;

    struct LiveEntry {
        uint32_t key;    // 24-bit CHIPID, or REF_KEY_FLAG | minor (51..59)
        int32_t sum;     // sum of raw RSSI (dBm)
        uint32_t sumsq;  // sum of rssi^2
        uint16_t n;      // sample count (capped at 65535)
        uint16_t pad;
    };

    struct SnapEntry {
        uint32_t key;
        int8_t mean;
        uint8_t stddev;
        uint16_t n;
    };

    static_assert(sizeof(LiveEntry) == 16, "LiveEntry must stay 16 bytes");
    static_assert(sizeof(SnapEntry) == 8, "SnapEntry must stay 8 bytes");

    void reset() {
        liveCount = 0;
        liveDropped = 0;
        snapCount = 0;
        snapDropped = 0;
        curWin = 0;
        snapWin = 0;
        pubDueAt = 0;
        hasWindow = false;
        hasSnap = false;
        pubPending = false;
    }

    void record(uint32_t key, int8_t rssi) {
        if (key == 0 || rssi >= 0 || rssi < -127) return;
        size_t nodeCount = 0, refCount = 0;
        for (size_t i = 0; i < liveCount; i++) {
            if (live[i].key == key) {
                if (live[i].n < 65535u) {
                    int32_t r = rssi;
                    live[i].sum += r;
                    live[i].sumsq += static_cast<uint32_t>(r * r);
                    live[i].n++;
                }
                return;
            }
            if (live[i].key & REF_KEY_FLAG) refCount++;
            else nodeCount++;
        }
        bool isRef = (key & REF_KEY_FLAG) != 0;
        if (liveCount >= MAX_ENTRIES || (isRef ? refCount >= MAX_REFS : nodeCount >= MAX_NEIGHBORS)) {
            if (liveDropped < 65535u) liveDropped++;
            return;
        }
        int32_t r = rssi;
        live[liveCount++] = LiveEntry{key, r, static_cast<uint32_t>(r * r), 1, 0};
    }

    // Pure math helper (can run outside spinlock on ESP32).
    static void computeSnapshot(const LiveEntry* src, size_t count, SnapEntry* dst) {
        for (size_t i = 0; i < count; i++) {
            const LiveEntry& e = src[i];
            double meanD = static_cast<double>(e.sum) / static_cast<double>(e.n);
            int meanI = static_cast<int>(std::lround(meanD));
            if (meanI < -127) meanI = -127;
            if (meanI > -1) meanI = -1;
            double varD = (static_cast<double>(e.sumsq) / static_cast<double>(e.n)) - (meanD * meanD);
            if (varD < 0.0) varD = 0.0;
            int sdI = static_cast<int>(std::lround(std::sqrt(varD)));
            if (sdI < 0) sdI = 0;
            if (sdI > 255) sdI = 255;
            dst[i] = SnapEntry{e.key, static_cast<int8_t>(meanI), static_cast<uint8_t>(sdI), e.n};
        }
    }

    // Step 1 for lock-minimized ESP32 rotation: drain live table quickly under spinlock without math.
    bool takeRotationBatch(uint64_t nowSecs, uint32_t selfChipId, LiveEntry* outLive,
                           size_t& outCount, uint16_t& outDropped, uint32_t& outCompletedWin) {
        uint32_t win = static_cast<uint32_t>(nowSecs / WINDOW_SECS);
        if (!hasWindow) {
            curWin = win;
            hasWindow = true;
            return false;
        }
        if (win == curWin) return false;
        outCompletedWin = curWin;
        outCount = liveCount;
        outDropped = liveDropped;
        if (liveCount > 0) std::memcpy(outLive, live, liveCount * sizeof(LiveEntry)); /* Flawfinder: ignore */
        liveCount = 0;
        liveDropped = 0;
        curWin = win;
        pubDueAt = nowSecs + (selfChipId % 240u);
        pubPending = true;
        return true;
    }

    // Step 2 for lock-minimized ESP32 rotation: install computed snapshot under spinlock.
    void commitSnapshot(uint32_t completedWin, const SnapEntry* entries, size_t count, uint16_t dropped) {
        if (count > MAX_ENTRIES) count = MAX_ENTRIES;
        snapWin = completedWin;
        snapCount = count;
        snapDropped = dropped;
        if (count > 0) std::memcpy(snap, entries, count * sizeof(SnapEntry)); /* Flawfinder: ignore */
        hasSnap = true;
    }

    // Step 3: peek/mark publish due separately so MQTT disconnect can retry until next window.
    bool isPublishDue(uint64_t nowSecs) const {
        return pubPending && hasSnap && nowSecs >= pubDueAt;
    }

    void markPublished() { pubPending = false; }

    bool takePublishDue(uint64_t nowSecs) {
        if (isPublishDue(nowSecs)) {
            pubPending = false;
            return true;
        }
        return false;
    }

    // Convenience single-call tick (host tests & single-threaded callers).
    bool tick(uint64_t nowSecs, uint32_t selfChipId) {
        LiveEntry tmpLive[MAX_ENTRIES];
        SnapEntry tmpSnap[MAX_ENTRIES];
        size_t cnt = 0;
        uint16_t drp = 0;
        uint32_t doneWin = 0;
        if (takeRotationBatch(nowSecs, selfChipId, tmpLive, cnt, drp, doneWin)) {
            computeSnapshot(tmpLive, cnt, tmpSnap);
            commitSnapshot(doneWin, tmpSnap, cnt, drp);
        }
        return takePublishDue(nowSecs);
    }

    bool hasSnapshot() const { return hasSnap; }
    uint32_t snapshotWindow() const { return snapWin; }
    size_t snapshotCount() const { return snapCount; }
    uint16_t snapshotDropped() const { return snapDropped; }
    const SnapEntry* snapshotEntries() const { return snap; }
    size_t currentLiveCount() const { return liveCount; }
    uint16_t currentLiveDropped() const { return liveDropped; }

    // Single shared formatter for BOTH ESP32 production (MQTT + HTTP) and host tests.
    // Uses %lu (32-bit unsigned long) — compatible with CONFIG_NEWLIB_NANO_FORMAT=y!
    static size_t formatEntries(char* buf, size_t cap, uint32_t win, const SnapEntry* entries,
                                size_t count, uint16_t dropped, bool validSnap) {
        if (!buf || cap < 64) return 0;
        if (!validSnap) {
            int n = std::snprintf(buf, cap, "{\"w\":0,\"n\":{},\"drop\":0}");
            return (n > 0 && static_cast<size_t>(n) < cap) ? static_cast<size_t>(n) : 0;
        }
        int pos = std::snprintf(buf, cap, "{\"w\":%lu,\"n\":{", static_cast<unsigned long>(win));
        if (pos < 0 || static_cast<size_t>(pos) >= cap) return 0;
        size_t off = static_cast<size_t>(pos);
        constexpr size_t kTailReserve = 24;
        for (size_t i = 0; i < count; i++) {
            char entry[40];
            int elen = 0;
            if (entries[i].key & REF_KEY_FLAG) {
                unsigned minor = static_cast<unsigned>(entries[i].key & 0xFFFFu);
                elen = std::snprintf(entry, sizeof(entry), "%s\"r%u\":[%d,%u,%u]",
                                     i ? "," : "", minor,
                                     static_cast<int>(entries[i].mean),
                                     static_cast<unsigned>(entries[i].stddev),
                                     static_cast<unsigned>(entries[i].n));
            } else {
                elen = std::snprintf(entry, sizeof(entry), "%s\"%06x\":[%d,%u,%u]",
                                     i ? "," : "", static_cast<unsigned>(entries[i].key & 0xFFFFFFu),
                                     static_cast<int>(entries[i].mean),
                                     static_cast<unsigned>(entries[i].stddev),
                                     static_cast<unsigned>(entries[i].n));
            }
            if (elen <= 0 || off + static_cast<size_t>(elen) + kTailReserve >= cap) break;
            std::memcpy(buf + off, entry, static_cast<size_t>(elen)); /* Flawfinder: ignore */
            off += static_cast<size_t>(elen);
        }
        int tail = std::snprintf(buf + off, cap - off, "},\"drop\":%u}", static_cast<unsigned>(dropped));
        if (tail < 0 || off + static_cast<size_t>(tail) >= cap) return 0;
        return off + static_cast<size_t>(tail);
    }

    size_t formatSnapshot(char* buf, size_t cap) const {
        return formatEntries(buf, cap, snapWin, snap, snapCount, snapDropped, hasSnap);
    }

   private:
    LiveEntry live[MAX_ENTRIES] = {};
    SnapEntry snap[MAX_ENTRIES] = {};
    size_t liveCount = 0;
    size_t snapCount = 0;
    uint16_t liveDropped = 0;
    uint16_t snapDropped = 0;
    uint32_t curWin = 0;
    uint32_t snapWin = 0;
    uint64_t pubDueAt = 0;
    bool hasWindow = false;
    bool hasSnap = false;
    bool pubPending = false;
};
