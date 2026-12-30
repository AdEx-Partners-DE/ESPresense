#include <ArduinoJson.h>
#include <cstdint>
#include <cstring>
#include <string>

#include <unity.h>

#include "IBeacon.h"
#include "NeighborMap.h"

namespace {

void buildMfg(uint8_t out[25], const uint8_t uuid[16], uint16_t major, uint16_t minor, int8_t tx = -59) {
    out[0] = 0x4c; out[1] = 0x00; out[2] = 0x02; out[3] = 0x15;
    std::memcpy(out + 4, uuid, 16);
    out[20] = static_cast<uint8_t>(major >> 8);
    out[21] = static_cast<uint8_t>(major & 0xFF);
    out[22] = static_cast<uint8_t>(minor >> 8);
    out[23] = static_cast<uint8_t>(minor & 0xFF);
    out[24] = static_cast<uint8_t>(tx);
}

static constexpr uint8_t kNodeUuid[16] = {
    0xe5, 0xca, 0x1a, 0xde, 0xf0, 0x07, 0xba, 0x11,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};
static constexpr uint8_t kCharmUuid[16] = {
    0x42, 0x6c, 0x75, 0x65, 0x43, 0x68, 0x61, 0x72,
    0x6d, 0x42, 0x65, 0x61, 0x63, 0x6f, 0x6e, 0x73
};
static constexpr uint8_t kOtherUuid[16] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00
};

void test_ibeacon_node_id_parsing_and_rejections(void) {
    uint8_t mfg[25];
    uint32_t chip = 0;
    buildMfg(mfg, kNodeUuid, 0x00a0, 0xeb7b);
    TEST_ASSERT_TRUE(iBeaconNodeId(mfg, sizeof(mfg), chip));
    TEST_ASSERT_EQUAL_HEX32(0xa0eb7bu, chip);

    buildMfg(mfg, kNodeUuid, 0x0000, 0x0000);
    TEST_ASSERT_FALSE(iBeaconNodeId(mfg, sizeof(mfg), chip));
    buildMfg(mfg, kNodeUuid, 0x0100, 0x0001);
    TEST_ASSERT_FALSE(iBeaconNodeId(mfg, sizeof(mfg), chip));

    buildMfg(mfg, kOtherUuid, 0x00a0, 0xeb7b);
    TEST_ASSERT_FALSE(iBeaconNodeId(mfg, sizeof(mfg), chip));
    buildMfg(mfg, kNodeUuid, 0x00a0, 0xeb7b);
    TEST_ASSERT_FALSE(iBeaconNodeId(mfg, 24, chip));
}

void test_ibeacon_ref_beacon_minor_51_to_59_boundaries(void) {
    uint8_t mfg[25];
    uint16_t minor = 0;
    for (uint16_t m : {1u, 2u, 3u, 4u, 11u, 50u, 60u}) {
        buildMfg(mfg, kCharmUuid, 3838, static_cast<uint16_t>(m));
        TEST_ASSERT_FALSE(iBeaconRefMinor(mfg, sizeof(mfg), minor));
    }
    buildMfg(mfg, kCharmUuid, 4949, 51);
    TEST_ASSERT_FALSE(iBeaconRefMinor(mfg, sizeof(mfg), minor));
    for (uint16_t m : {51u, 55u, 59u}) {
        buildMfg(mfg, kCharmUuid, 3838, static_cast<uint16_t>(m));
        TEST_ASSERT_TRUE(iBeaconRefMinor(mfg, sizeof(mfg), minor));
        TEST_ASSERT_EQUAL_UINT16(m, minor);
    }
}

void test_record_mean_stddev_rssi_bounds_and_saturation(void) {
    NeighborMap nm;
    nm.reset();
    // Reject invalid RSSI: 0, +5, -128
    nm.record(0, -60);
    nm.record(0xa0eb7b, 0);
    nm.record(0xa0eb7b, 5);
    nm.record(0xa0eb7b, static_cast<int8_t>(-128));
    TEST_ASSERT_EQUAL_UINT(0, nm.currentLiveCount());

    // -127 is valid lower bound
    nm.record(0x111111, -127);
    TEST_ASSERT_EQUAL_UINT(1, nm.currentLiveCount());

    // Mean -70, stddev 2 for [-72, -68, -72, -68]
    nm.record(0xa0eb7b, -72);
    nm.record(0xa0eb7b, -68);
    nm.record(0xa0eb7b, -72);
    nm.record(0xa0eb7b, -68);

    // Saturation at n=65535 (no wrap to 0)
    for (int i = 0; i < 65540; i++) nm.record(0x222222, -60);

    // Fill to 48 node entries + 2 extra nodes dropped, THEN add all 9 reserved ref beacons (r51..r59) — none dropped!
    for (uint32_t id = 1; id <= 47; id++) nm.record(id, -80);
    TEST_ASSERT_EQUAL_UINT(48, nm.currentLiveCount());
    TEST_ASSERT_EQUAL_UINT16(2, nm.currentLiveDropped());
    for (uint32_t minor = 51; minor <= 59; minor++) nm.record(NeighborMap::REF_KEY_FLAG | minor, -65);
    TEST_ASSERT_EQUAL_UINT(57, nm.currentLiveCount());
    TEST_ASSERT_EQUAL_UINT16(2, nm.currentLiveDropped());
    // 10th distinct ref key is dropped without evicting any node or ref
    nm.record(NeighborMap::REF_KEY_FLAG | 60u, -65);
    TEST_ASSERT_EQUAL_UINT(57, nm.currentLiveCount());
    TEST_ASSERT_EQUAL_UINT16(3, nm.currentLiveDropped());

    TEST_ASSERT_FALSE(nm.tick(1000, 10));
    TEST_ASSERT_FALSE(nm.tick(1199, 10));
    TEST_ASSERT_FALSE(nm.tick(1200, 10));
    TEST_ASSERT_TRUE(nm.hasSnapshot());
    TEST_ASSERT_EQUAL_UINT32(3u, nm.snapshotWindow());
    TEST_ASSERT_EQUAL_INT8(-127, nm.snapshotEntries()[0].mean);
    TEST_ASSERT_EQUAL_INT8(-70, nm.snapshotEntries()[1].mean);
    TEST_ASSERT_EQUAL_UINT8(2, nm.snapshotEntries()[1].stddev);
    TEST_ASSERT_EQUAL_UINT16(65535u, nm.snapshotEntries()[2].n);
    TEST_ASSERT_EQUAL_INT8(-60, nm.snapshotEntries()[2].mean);
    TEST_ASSERT_FALSE(nm.tick(1209, 10));
    TEST_ASSERT_TRUE(nm.tick(1210, 10));
    TEST_ASSERT_FALSE(nm.tick(1215, 10));
}

void test_shared_formatter_valid_json_worst_case_57_entries(void) {
    // Test empty / no snapshot first
    char buf[1792];
    size_t elen = NeighborMap::formatEntries(buf, sizeof(buf), 0, nullptr, 0, 0, false);
    TEST_ASSERT_GREATER_THAN_UINT(10, elen);
    DynamicJsonDocument doc(8192);
    TEST_ASSERT_TRUE(deserializeJson(doc, buf, elen) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_UINT32(0u, doc["w"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(0u, doc["drop"].as<uint32_t>());

    // Worst-case 57 entries (48 neighbors + 9 refs) with maximum digits [-127,255,65535] and drop=65535
    NeighborMap::SnapEntry worst[NeighborMap::MAX_ENTRIES];
    for (size_t i = 0; i < NeighborMap::MAX_ENTRIES; i++) {
        uint32_t key = (i < 9) ? (NeighborMap::REF_KEY_FLAG | static_cast<uint32_t>(51u + i))
                               : static_cast<uint32_t>(0xabcdefu - i);
        worst[i] = NeighborMap::SnapEntry{key, -127, 255, 65535u};
    }
    size_t wlen = NeighborMap::formatEntries(buf, sizeof(buf), 5995400u, worst, NeighborMap::MAX_ENTRIES, 65535u, true);
    TEST_ASSERT_GREATER_THAN_UINT(1200, wlen);
    TEST_ASSERT_LESS_THAN_UINT(sizeof(buf), wlen);
    doc.clear();
    TEST_ASSERT_TRUE(deserializeJson(doc, buf, wlen) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_UINT32(5995400u, doc["w"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(65535u, doc["drop"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT(57, doc["n"].as<JsonObject>().size());
    TEST_ASSERT_EQUAL_INT(-127, doc["n"]["r59"][0].as<int>());
    TEST_ASSERT_EQUAL_INT(255, doc["n"]["r59"][1].as<int>());
    TEST_ASSERT_EQUAL_INT(65535, doc["n"]["r59"][2].as<int>());

    // Tight buffer still produces valid JSON parseable by ArduinoJson
    char small[120];
    size_t slen = NeighborMap::formatEntries(small, sizeof(small), 5995400u, worst, NeighborMap::MAX_ENTRIES, 7u, true);
    doc.clear();
    TEST_ASSERT_TRUE(deserializeJson(doc, small, slen) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_UINT32(7u, doc["drop"].as<uint32_t>());
}

void test_publish_retry_preserved_until_marked_published(void) {
    NeighborMap nm;
    nm.reset();
    nm.record(0xa0eb7b, -70);
    NeighborMap::LiveEntry tmpLive[NeighborMap::MAX_ENTRIES];
    NeighborMap::SnapEntry tmpSnap[NeighborMap::MAX_ENTRIES];
    size_t cnt = 0;
    uint16_t drp = 0;
    uint32_t doneWin = 0;
    TEST_ASSERT_FALSE(nm.takeRotationBatch(100, 10, tmpLive, cnt, drp, doneWin));
    TEST_ASSERT_TRUE(nm.takeRotationBatch(300, 10, tmpLive, cnt, drp, doneWin));
    NeighborMap::computeSnapshot(tmpLive, cnt, tmpSnap);
    nm.commitSnapshot(doneWin, tmpSnap, cnt, drp);
    TEST_ASSERT_FALSE(nm.isPublishDue(309));
    // Stays due across multiple retries when MQTT is disconnected
    TEST_ASSERT_TRUE(nm.isPublishDue(310));
    TEST_ASSERT_TRUE(nm.isPublishDue(315));
    TEST_ASSERT_TRUE(nm.isPublishDue(320));
    nm.markPublished();
    TEST_ASSERT_FALSE(nm.isPublishDue(325));
}

void test_ntp_jump_empty_window_and_backward_time(void) {
    NeighborMap nm;
    nm.reset();
    TEST_ASSERT_FALSE(nm.tick(100, 50));  // win 0 (monotonic)
    nm.record(0xa0eb7b, -70);
    // NTP jump to epoch 1798620000 (win = 5995400)
    TEST_ASSERT_FALSE(nm.tick(1798620000ULL, 50));
    TEST_ASSERT_EQUAL_UINT32(0u, nm.snapshotWindow());  // first snap carries completed monotonic win 0
    TEST_ASSERT_TRUE(nm.tick(1798620050ULL, 50));
    // Empty next window (no packets recorded) still rotates cleanly to w=5995400
    TEST_ASSERT_FALSE(nm.tick(1798620300ULL, 50));
    TEST_ASSERT_EQUAL_UINT32(5995400u, nm.snapshotWindow());
    TEST_ASSERT_EQUAL_UINT(0u, nm.snapshotCount());
    // Backward clock jump into an earlier window (5995399) does not crash or burst
    TEST_ASSERT_FALSE(nm.tick(1798619800ULL, 50));
    TEST_ASSERT_TRUE(nm.tick(1798619850ULL, 50));
    TEST_ASSERT_FALSE(nm.tick(1798619855ULL, 50));
}

}  // namespace

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_ibeacon_node_id_parsing_and_rejections);
    RUN_TEST(test_ibeacon_ref_beacon_minor_51_to_59_boundaries);
    RUN_TEST(test_record_mean_stddev_rssi_bounds_and_saturation);
    RUN_TEST(test_shared_formatter_valid_json_worst_case_57_entries);
    RUN_TEST(test_publish_retry_preserved_until_marked_published);
    RUN_TEST(test_ntp_jump_empty_window_and_backward_time);
    return UNITY_END();
}
