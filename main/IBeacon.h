#pragma once
// Pure parser for the Apple iBeacon manufacturer-data frame, shared by the advert accessor and
// host tests. Layout: [0..1] 0x004c LE, [2] 0x02, [3] 0x15, [4..19] uuid, [20..21] major,
// [22..23] minor, [24] rssi@1m.
#include <cstddef>
#include <cstdint>
#include <cstring>

// The node's own iBeacon advertisement: flags, then Apple manufacturer data with the uuid
// big-endian (uuidLE is its little-endian bytes, as NimBLE stores a 128-bit uuid), major, minor
// and tx (rssi@1m) as the last byte. Returns the length, 30; out needs 31 bytes.
inline size_t buildIBeaconAdv(uint8_t out[31], const uint8_t uuidLE[16], uint16_t major, uint16_t minor, int8_t tx) {
    uint8_t* p = out;
    *p++ = 2; *p++ = 0x01; *p++ = 0x04;  // flags: BR/EDR not supported
    *p++ = 26; *p++ = 0xFF; *p++ = 0x4C; *p++ = 0x00; *p++ = 0x02; *p++ = 0x15;
    for (int i = 15; i >= 0; i--) *p++ = uuidLE[i];
    *p++ = major >> 8; *p++ = major & 0xFF;
    *p++ = minor >> 8; *p++ = minor & 0xFF;
    *p++ = (uint8_t)tx;
    return p - out;
}

// Puts tx in a payload from buildIBeaconAdv. Returns true if it changed, i.e. the advertisement
// needs to be sent again; false for an unchanged tx or an empty (not yet built) payload.
inline bool setIBeaconTx(uint8_t* adv, size_t len, int8_t tx) {
    if (!len || (int8_t)adv[len - 1] == tx) return false;
    adv[len - 1] = (uint8_t)tx;
    return true;
}

inline bool iBeaconUuid(const uint8_t* mfg, size_t len, uint8_t out[16]) {
    if (len != 25 || mfg[0] != 0x4c || mfg[1] != 0x00 || mfg[2] != 0x02 || mfg[3] != 0x15) return false;
    memcpy(out, mfg + 4, 16); /* Flawfinder: ignore */
    return true;
}

// ESPresense node self-beacon: UUID e5ca1ade-f007-ba11-0000-000000000000, big-endian major/minor = 24-bit CHIPID.
inline bool iBeaconNodeId(const uint8_t* mfg, size_t len, uint32_t& outChipId) {
    static constexpr uint8_t kNodeUuid[16] = {
        0xe5, 0xca, 0x1a, 0xde, 0xf0, 0x07, 0xba, 0x11,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    if (len != 25 || mfg[0] != 0x4c || mfg[1] != 0x00 || mfg[2] != 0x02 || mfg[3] != 0x15) return false;
    if (memcmp(mfg + 4, kNodeUuid, 16) != 0) return false;
    uint16_t major = (uint16_t(mfg[20]) << 8) | mfg[21];
    uint16_t minor = (uint16_t(mfg[22]) << 8) | mfg[23];
    uint32_t chip = (uint32_t(major) << 16) | minor;
    if (chip == 0 || chip > 0xFFFFFFu) return false;
    outChipId = chip;
    return true;
}

// Static BlueCharm reference beacons: UUID 426c7565-4368-6172-6d42-6561636f6e73, major 3838, minor 51..59.
inline bool iBeaconRefMinor(const uint8_t* mfg, size_t len, uint16_t& outMinor) {
    static constexpr uint8_t kCharmUuid[16] = {
        0x42, 0x6c, 0x75, 0x65, 0x43, 0x68, 0x61, 0x72,
        0x6d, 0x42, 0x65, 0x61, 0x63, 0x6f, 0x6e, 0x73
    };
    if (len != 25 || mfg[0] != 0x4c || mfg[1] != 0x00 || mfg[2] != 0x02 || mfg[3] != 0x15) return false;
    if (memcmp(mfg + 4, kCharmUuid, 16) != 0) return false;
    uint16_t major = (uint16_t(mfg[20]) << 8) | mfg[21];
    uint16_t minor = (uint16_t(mfg[22]) << 8) | mfg[23];
    if (major != 3838 || minor < 51 || minor > 59) return false;
    outMinor = minor;
    return true;
}

// Decides which same-MAC fingerprint an advert feeds. Feed candidates newest first; a fingerprint
// locked to the advert's UUID wins immediately, otherwise the newest fingerprint with no UUID yet,
// otherwise none (caller creates one). A non-iBeacon advert takes the newest candidate.
struct IBeaconPick {
    static constexpr size_t none = static_cast<size_t>(-1);
    bool isBeacon;
    uint16_t crc;
    size_t locked = none, unlocked = none;

    // Returns true when the search can stop.
    bool consider(size_t i, bool hasUuid, uint16_t uuidCrc) {
        if (!isBeacon || (hasUuid && uuidCrc == crc)) {
            locked = i;
            return true;
        }
        if (!hasUuid && unlocked == none) unlocked = i;
        return false;
    }
    size_t result() const { return locked != none ? locked : unlocked; }
};
