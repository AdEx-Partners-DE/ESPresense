#include <string>
#include <vector>

#include <unity.h>

#include "BssidParser.h"

namespace {

void test_empty_and_whitespace(void) {
    std::vector<std::string> out;
    TEST_ASSERT_TRUE(BssidParser::parseList("", out));
    TEST_ASSERT_EQUAL_UINT(0, out.size());
    TEST_ASSERT_TRUE(BssidParser::parseList("  , ; \t\r\n ", out));
    TEST_ASSERT_EQUAL_UINT(0, out.size());
}

void test_single_normalized_uppercase(void) {
    std::vector<std::string> out;
    TEST_ASSERT_TRUE(BssidParser::parseList("fc:22:1c:80:6c:08", out));
    TEST_ASSERT_EQUAL_UINT(1, out.size());
    TEST_ASSERT_EQUAL_STRING("FC:22:1C:80:6C:08", out[0].c_str());
}

void test_two_entries_mixed_separators(void) {
    std::vector<std::string> out;
    TEST_ASSERT_TRUE(BssidParser::parseList("  fc:22:1c:80:6c:08 , 80:3f:5d:74:7d:26; ", out));
    TEST_ASSERT_EQUAL_UINT(2, out.size());
    TEST_ASSERT_EQUAL_STRING("FC:22:1C:80:6C:08", out[0].c_str());
    TEST_ASSERT_EQUAL_STRING("80:3F:5D:74:7D:26", out[1].c_str());
}

void test_three_valid_entries_truncated_to_two(void) {
    std::vector<std::string> out;
    TEST_ASSERT_TRUE(BssidParser::parseList("fc:22:1c:80:6c:08,80:3f:5d:74:7d:26,fc:22:1c:40:73:b6", out));
    TEST_ASSERT_EQUAL_UINT(2, out.size());
    TEST_ASSERT_EQUAL_STRING("FC:22:1C:80:6C:08", out[0].c_str());
    TEST_ASSERT_EQUAL_STRING("80:3F:5D:74:7D:26", out[1].c_str());
}

void test_rejects_zero_broadcast_multicast(void) {
    std::vector<std::string> out;
    TEST_ASSERT_FALSE(BssidParser::parseList("00:00:00:00:00:00", out));
    TEST_ASSERT_EQUAL_UINT(0, out.size());
    TEST_ASSERT_FALSE(BssidParser::parseList("FF:FF:FF:FF:FF:FF", out));
    TEST_ASSERT_EQUAL_UINT(0, out.size());
    // Multicast bit (LSB of first octet = 1)
    TEST_ASSERT_FALSE(BssidParser::parseList("01:00:5E:00:00:01", out));
    TEST_ASSERT_EQUAL_UINT(0, out.size());
}

void test_rejects_malformed_and_rolls_back_partial_list(void) {
    std::vector<std::string> out;
    TEST_ASSERT_FALSE(BssidParser::parseList("fc:22:1c:80:6c:08,bad-mac", out));
    TEST_ASSERT_EQUAL_UINT(0, out.size());
    TEST_ASSERT_FALSE(BssidParser::parseList("fc:22:1c:80:6c:0", out));
    TEST_ASSERT_FALSE(BssidParser::parseList("fc:22:1c:80:6c:08:99", out));
    TEST_ASSERT_FALSE(BssidParser::parseList("fc-22-1c-80-6c-08", out));
    TEST_ASSERT_FALSE(BssidParser::parseList("+1:22:1c:80:6c:08", out));
    TEST_ASSERT_FALSE(BssidParser::parseList("gg:22:1c:80:6c:08", out));
}

void test_edge_cases_locally_administered_duplicates_and_bad_third(void) {
    std::vector<std::string> out;
    // Locally administered unicast MAC (bit 1 set, bit 0 clear) is valid.
    TEST_ASSERT_TRUE(BssidParser::parseList("02:aa:bb:cc:dd:ee", out));
    TEST_ASSERT_EQUAL_UINT(1, out.size());
    TEST_ASSERT_EQUAL_STRING("02:AA:BB:CC:DD:EE", out[0].c_str());
    // Duplicate entries are syntactically accepted (runtime avoid checks by BSSID value).
    TEST_ASSERT_TRUE(BssidParser::parseList("fc:22:1c:80:6c:08,fc:22:1c:80:6c:08", out));
    TEST_ASSERT_EQUAL_UINT(2, out.size());
    // An invalid third entry rejects the entire list cleanly.
    TEST_ASSERT_FALSE(BssidParser::parseList("fc:22:1c:80:6c:08,80:3f:5d:74:7d:26,not-a-mac", out));
    TEST_ASSERT_EQUAL_UINT(0, out.size());
}

}  // namespace

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_empty_and_whitespace);
    RUN_TEST(test_single_normalized_uppercase);
    RUN_TEST(test_two_entries_mixed_separators);
    RUN_TEST(test_three_valid_entries_truncated_to_two);
    RUN_TEST(test_rejects_zero_broadcast_multicast);
    RUN_TEST(test_rejects_malformed_and_rolls_back_partial_list);
    RUN_TEST(test_edge_cases_locally_administered_duplicates_and_bad_third);
    return UNITY_END();
}
