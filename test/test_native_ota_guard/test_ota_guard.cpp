#include <cstdint>
#include <unity.h>

#include "OtaGuardLogic.h"

namespace {

using OtaGuardLogic::BootAction;
using OtaGuardLogic::BootInput;
using OtaGuardLogic::ResetKind;
using OtaGuardLogic::canConfirmGood;
using OtaGuardLogic::evaluateBoot;

void test_confirmed_good_and_clears_stale_trial(void) {
    BootInput in{0xAAAULL, 0xAAAULL, 0xAAAULL, 3, ResetKind::PanicOrWatchdog, true, 0xBBBULL, true};
    auto dec = evaluateBoot(in);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(BootAction::ConfirmedGood), static_cast<int>(dec.action));
    TEST_ASSERT_TRUE(dec.clearTrialOnConfirmed);
    TEST_ASSERT_EQUAL_UINT8(0, dec.nextFails);
}

void test_new_trial_resets_counter_even_if_previous_trial_had_fails(void) {
    // Switching from an unconfirmed v1 (fails=4) to a newly flashed v2 must start cleanly at 0.
    BootInput in{0x222ULL, 0x111ULL, 0x111ULL, 4, ResetKind::SoftwareOrOther, true, 0x111ULL, true};
    auto dec = evaluateBoot(in);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(BootAction::StartTrial), static_cast<int>(dec.action));
    TEST_ASSERT_EQUAL_UINT64(0x222ULL, dec.nextTrialSha);
    TEST_ASSERT_EQUAL_UINT8(0, dec.nextFails);
}

void test_poweron_brownout_never_triggers_rollback(void) {
    BootInput in{0x222ULL, 0x111ULL, 0x222ULL, 5, ResetKind::PowerOrBrownout, true, 0x111ULL, true};
    auto dec = evaluateBoot(in);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(BootAction::ContinueTrial), static_cast<int>(dec.action));
    TEST_ASSERT_EQUAL_UINT8(5, dec.nextFails);
}

void test_three_panics_roll_back_only_to_known_good_sha(void) {
    // 2 + 2 = 4 -> continue
    BootInput b1{0x222ULL, 0x111ULL, 0x222ULL, 2, ResetKind::PanicOrWatchdog, true, 0x111ULL, true};
    auto d1 = evaluateBoot(b1);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(BootAction::ContinueTrial), static_cast<int>(d1.action));
    TEST_ASSERT_EQUAL_UINT8(4, d1.nextFails);

    // 4 + 2 = 6 with other == goodSha -> rollback
    BootInput b2{0x222ULL, 0x111ULL, 0x222ULL, 4, ResetKind::PanicOrWatchdog, true, 0x111ULL, true};
    auto d2 = evaluateBoot(b2);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(BootAction::RollbackToOther), static_cast<int>(d2.action));

    // 4 + 2 = 6 with other == arbitrary v5 image != goodSha -> BLOCKED!
    BootInput b3{0x222ULL, 0x111ULL, 0x222ULL, 4, ResetKind::PanicOrWatchdog, true, 0x999ULL, true};
    auto d3 = evaluateBoot(b3);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(BootAction::RollbackBlocked), static_cast<int>(d3.action));

    // Bootstrap (goodSha == 0): v5 other slot allowed, v4 other slot blocked!
    BootInput b4{0x222ULL, 0ULL, 0x222ULL, 4, ResetKind::PanicOrWatchdog, true, 0x111ULL, true};
    TEST_ASSERT_EQUAL_INT(static_cast<int>(BootAction::RollbackToOther), static_cast<int>(evaluateBoot(b4).action));
    BootInput b5{0x222ULL, 0ULL, 0x222ULL, 4, ResetKind::PanicOrWatchdog, true, 0x111ULL, false};
    TEST_ASSERT_EQUAL_INT(static_cast<int>(BootAction::RollbackBlocked), static_cast<int>(evaluateBoot(b5).action));
}

void test_can_confirm_good_requires_all_five_health_signals(void) {
    TEST_ASSERT_TRUE(canConfirmGood(600ULL, 120000UL, true, true, true));
    TEST_ASSERT_FALSE(canConfirmGood(599ULL, 120000UL, true, true, true));
    TEST_ASSERT_FALSE(canConfirmGood(600ULL, 119999UL, true, true, true));
    TEST_ASSERT_FALSE(canConfirmGood(600ULL, 120000UL, false, true, true));
    TEST_ASSERT_FALSE(canConfirmGood(600ULL, 120000UL, true, false, true));
    TEST_ASSERT_FALSE(canConfirmGood(600ULL, 120000UL, true, true, false));
}

}  // namespace

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_confirmed_good_and_clears_stale_trial);
    RUN_TEST(test_new_trial_resets_counter_even_if_previous_trial_had_fails);
    RUN_TEST(test_poweron_brownout_never_triggers_rollback);
    RUN_TEST(test_three_panics_roll_back_only_to_known_good_sha);
    RUN_TEST(test_can_confirm_good_requires_all_five_health_signals);
    return UNITY_END();
}
