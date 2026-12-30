#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace Neighbors {
void record(uint32_t key, int8_t rssi);
uint32_t seenCount();
void tickPublish(uint32_t selfChipId, const std::string& topic);
size_t copySnapshotJson(char* buf, size_t cap);
}  // namespace Neighbors
