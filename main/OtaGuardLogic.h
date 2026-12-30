#pragma once
// Pure host-testable OTA rollback & confirmation state machine (zero ESP-IDF deps).
#include <cstdint>

namespace OtaGuardLogic {

constexpr uint8_t ROLLBACK_SCORE_THRESHOLD = 6;
constexpr uint64_t CONFIRM_MIN_UPTIME_SECS = 600ULL;
constexpr unsigned long CONFIRM_MIN_IP_STABLE_MS = 120000UL;

// Reset reason categories mapped from esp_reset_reason_t in Updater.cpp.
enum class ResetKind : uint8_t {
    PowerOrBrownout = 0,  // 0 points (power loss must never trigger rollback)
    SoftwareOrOther = 1,  // 1 point
    PanicOrWatchdog = 2,  // 2 points (3 crashes roll back)
};

inline uint8_t resetPenalty(ResetKind kind) {
    return static_cast<uint8_t>(kind);
}

enum class BootAction : uint8_t {
    ConfirmedGood,       // running == good_sha
    StartTrial,          // first boot of a new image (reset fails=0, trial=running)
    ContinueTrial,       // accumulate weighted score, stay on trial
    RollbackToOther,     // score >= 6 and other slot is safe target
    RollbackBlocked,     // score >= 6 but other slot is NOT a safe target
};

struct BootInput {
    uint64_t curSha;
    uint64_t goodSha;
    uint64_t trialSha;
    uint8_t prevFails;
    ResetKind resetKind;
    bool otherSlotValid;
    uint64_t otherSha;
    bool otherIsV5;
};

struct BootDecision {
    BootAction action;
    uint64_t nextTrialSha;
    uint8_t nextFails;
    bool clearTrialOnConfirmed;
};

inline bool isSafeRollbackTarget(const BootInput& in) {
    if (!in.otherSlotValid || in.otherSha == in.curSha) return false;
    // Strictly prefer known goodSha when present; only allow generic v5 bootstrap fallback if goodSha == 0.
    if (in.goodSha != 0) return in.otherSha == in.goodSha;
    return in.otherIsV5;
}

inline BootDecision evaluateBoot(const BootInput& in) {
    if (in.goodSha != 0 && in.goodSha == in.curSha) {
        return BootDecision{BootAction::ConfirmedGood, 0, 0, (in.prevFails != 0 || in.trialSha != 0)};
    }
    if (in.trialSha != in.curSha) {
        return BootDecision{BootAction::StartTrial, in.curSha, 0, false};
    }
    uint8_t p = resetPenalty(in.resetKind);
    uint8_t nextFails = (in.prevFails + p > 255) ? 255 : static_cast<uint8_t>(in.prevFails + p);
    if (nextFails >= ROLLBACK_SCORE_THRESHOLD) {
        if (isSafeRollbackTarget(in)) {
            return BootDecision{BootAction::RollbackToOther, 0, 0, false};
        }
        return BootDecision{BootAction::RollbackBlocked, in.curSha, nextFails, false};
    }
    return BootDecision{BootAction::ContinueTrial, in.curSha, nextFails, false};
}

inline bool canConfirmGood(uint64_t uptimeSecs, unsigned long ipStableMs,
                           bool advertsIncreased, bool bleFresh, bool mqttTeleConfirmed) {
    return uptimeSecs >= CONFIRM_MIN_UPTIME_SECS &&
           ipStableMs >= CONFIRM_MIN_IP_STABLE_MS &&
           advertsIncreased &&
           bleFresh &&
           mqttTeleConfirmed;
}

}  // namespace OtaGuardLogic
