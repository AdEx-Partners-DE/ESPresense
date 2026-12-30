#include "Neighbors.h"

#include <atomic>
#include <ctime>

#include "NeighborMap.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "mqtt.h"

namespace Neighbors {
namespace {
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
NeighborMap map;
// Static BSS buffers accessed only from loopTask (zero stack > 512 B, zero heap churn).
NeighborMap::LiveEntry workLive[NeighborMap::MAX_ENTRIES];
NeighborMap::SnapEntry workSnap[NeighborMap::MAX_ENTRIES];
char pubBuf[1792];
std::atomic<uint32_t> interceptedCount{0};

uint64_t currentWindowClockSecs() {
    time_t now = std::time(nullptr);
    if (now > 1700000000L) return static_cast<uint64_t>(now);
    return static_cast<uint64_t>(esp_timer_get_time() / 1000000ULL);
}
}  // namespace

void record(uint32_t key, int8_t rssi) {
    interceptedCount.fetch_add(1, std::memory_order_relaxed);
    portENTER_CRITICAL(&mux);
    map.record(key, rssi);
    portEXIT_CRITICAL(&mux);
}

uint32_t seenCount() { return interceptedCount.load(std::memory_order_relaxed); }

size_t copySnapshotJson(char* buf, size_t cap) {
    // Re-entrant across loopTask and httpd task; 57 * 8 = 456 B stays below the 512 B stack limit.
    NeighborMap::SnapEntry localSnap[NeighborMap::MAX_ENTRIES];
    size_t count = 0;
    uint32_t win = 0;
    uint16_t dropped = 0;
    bool hasSnap = false;
    portENTER_CRITICAL(&mux);
    hasSnap = map.hasSnapshot();
    if (hasSnap) {
        win = map.snapshotWindow();
        count = map.snapshotCount();
        dropped = map.snapshotDropped();
        if (count > NeighborMap::MAX_ENTRIES) count = NeighborMap::MAX_ENTRIES;
        if (count > 0) std::memcpy(localSnap, map.snapshotEntries(), count * sizeof(NeighborMap::SnapEntry));
    }
    portEXIT_CRITICAL(&mux);
    return NeighborMap::formatEntries(buf, cap, win, localSnap, count, dropped, hasSnap);
}

void tickPublish(uint32_t selfChipId, const std::string& topic) {
    uint64_t nowSecs = currentWindowClockSecs();
    size_t cnt = 0;
    uint16_t drp = 0;
    uint32_t doneWin = 0;
    bool rotated = false;
    portENTER_CRITICAL(&mux);
    rotated = map.takeRotationBatch(nowSecs, selfChipId, workLive, cnt, drp, doneWin);
    portEXIT_CRITICAL(&mux);

    if (rotated) {
        // Run double division + sqrt OUTSIDE the spinlock so interrupts stay unblocked.
        NeighborMap::computeSnapshot(workLive, cnt, workSnap);
        portENTER_CRITICAL(&mux);
        map.commitSnapshot(doneWin, workSnap, cnt, drp);
        portEXIT_CRITICAL(&mux);
    }

    // Do NOT consume pubPending while MQTT is down; retry on subsequent ticks until next window.
    if (!Mqtt::connected()) return;
    bool due = false;
    portENTER_CRITICAL(&mux);
    due = map.isPublishDue(nowSecs);
    portEXIT_CRITICAL(&mux);

    if (!due) return;
    size_t len = copySnapshotJson(pubBuf, sizeof(pubBuf));
    if (len > 0 && pub(topic.c_str(), 0, false, pubBuf, len)) {
        portENTER_CRITICAL(&mux);
        map.markPublished();
        portEXIT_CRITICAL(&mux);
    }
}

}  // namespace Neighbors
