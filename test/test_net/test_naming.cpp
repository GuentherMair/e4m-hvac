#include <unity.h>

#include <string>
#include <string_view>

#include "e4m/net/naming.hpp"
#include "e4m/settings/rules.hpp"
#include "e4m/types.hpp"
#include "suites.hpp"

using namespace e4m::net;

namespace {

void check_sv(std::string_view expected, std::string_view actual) {
  TEST_ASSERT_EQUAL_UINT32(expected.size(), actual.size());
  TEST_ASSERT_EQUAL_STRING_LEN(expected.data(), actual.data(), expected.size());
}

void test_setup_ap_ssid_uses_last_three_bytes_uppercase_padded() {
  check_sv("HVAC-010203", setup_ap_ssid({0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03}).view());
  check_sv("HVAC-DDEEFF", setup_ap_ssid({0x00, 0x11, 0x22, 0xDD, 0xEE, 0xFF}).view());
  // Legacy printed the bytes reversed and without zero padding.
  check_sv("HVAC-000A0B", setup_ap_ssid({0x10, 0x20, 0x30, 0x00, 0x0A, 0x0B}).view());
  check_sv("HVAC-000000", setup_ap_ssid({0, 0, 0, 0, 0, 0}).view());
}

void test_setup_ap_password_is_full_mac_lowercase_hex() {
  check_sv("aabbcc010203", setup_ap_password({0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03}).view());
  check_sv("00000a0b0c0d", setup_ap_password({0, 0, 0x0A, 0x0B, 0x0C, 0x0D}).view());
  // WPA2-PSK needs 8..63 characters.
  TEST_ASSERT_EQUAL_UINT32(12, setup_ap_password({1, 2, 3, 4, 5, 6}).view().size());
}

void test_default_hostname_is_lowercase_and_valid() {
  check_sv("hvac-ccddee", default_hostname({0xAA, 0xBB, 0x0C, 0xCC, 0xDD, 0xEE}).view());
  check_sv("hvac-000a0b", default_hostname({1, 2, 3, 0x00, 0x0A, 0x0B}).view());
  TEST_ASSERT_TRUE(is_valid_hostname(default_hostname({9, 9, 9, 9, 9, 9}).view()));
}

struct HostCase {
  const char* name;
  bool valid;
};

void test_hostname_validation_table() {
  const std::string max32(32, 'a');
  const std::string over33(33, 'a');
  const HostCase table[] = {
      {"a", true},
      {"hvac-1a2b3c", true},
      {"a-b", true},
      {"0123", true},
      {"", false},
      {"-a", false},
      {"a-", false},
      {"-", false},
      {"Hvac", false},
      {"HVAC", false},
      {"a_b", false},
      {"a b", false},
      {"a.b", false},
      {"caf\xc3\xa9", false},
      {"a\n", false},
      {"<b>", false},
      {max32.c_str(), true},
      {over33.c_str(), false},
  };
  for (const auto& c : table) {
    TEST_ASSERT_EQUAL_MESSAGE(c.valid, is_valid_hostname(c.name), c.name);
  }
  const std::string with_nul("ab\0cd", 5);
  TEST_ASSERT_FALSE(is_valid_hostname(with_nul));
}

void test_effective_hostname_falls_back_when_invalid_or_empty() {
  const Mac mac{1, 2, 3, 0xA1, 0xB2, 0xC3};
  check_sv("my-unit", effective_hostname("my-unit", mac).view());
  check_sv("hvac-a1b2c3", effective_hostname("", mac).view());
  check_sv("hvac-a1b2c3", effective_hostname("Bad Name", mac).view());
  check_sv("hvac-a1b2c3", effective_hostname("-x", mac).view());
}

void test_sta_credential_validation_table() {
  const std::string ssid32(32, 's');
  const std::string ssid33(33, 's');
  const std::string psk63(63, 'p');
  const std::string psk64(64, 'p');
  const std::string psk64hex(64, 'a');
  const std::string nul_ssid("ab\0c", 4);
  TEST_ASSERT_TRUE(is_valid_sta_ssid("home"));
  TEST_ASSERT_TRUE(is_valid_sta_ssid("a"));
  TEST_ASSERT_TRUE(is_valid_sta_ssid(ssid32));
  TEST_ASSERT_FALSE(is_valid_sta_ssid(""));
  TEST_ASSERT_FALSE(is_valid_sta_ssid(ssid33));
  TEST_ASSERT_FALSE(is_valid_sta_ssid(nul_ssid));

  TEST_ASSERT_TRUE(is_valid_sta_psk(""));          // open network
  TEST_ASSERT_FALSE(is_valid_sta_psk("1234567"));  // 7: rejected by WPA2
  TEST_ASSERT_TRUE(is_valid_sta_psk("12345678"));
  TEST_ASSERT_TRUE(is_valid_sta_psk(psk63));
  TEST_ASSERT_FALSE(is_valid_sta_psk(psk64));
  TEST_ASSERT_FALSE(is_valid_sta_psk(psk64hex));  // raw keys are unsupported
  TEST_ASSERT_FALSE(is_valid_sta_psk("caf\xc3\xa9-caf\xc3\xa9"));
  TEST_ASSERT_FALSE(is_valid_sta_psk(std::string(65, 'a')));
  TEST_ASSERT_FALSE(is_valid_sta_psk("pass\x01word"));
  TEST_ASSERT_TRUE(is_valid_sta_psk("with space ok"));
}

// One rule each, owned by settings: whatever is stored is also usable.
void test_hostname_and_psk_rules_are_the_settings_rules() {
  for (int c = 0; c < 256; ++c) {
    const std::string ch(1, static_cast<char>(c));
    for (const std::string& s : {ch, "ab" + ch, ch + "ab", "abcdefg" + ch}) {
      TEST_ASSERT_EQUAL(!e4m::settings::check_hostname(s), is_valid_hostname(s));
      TEST_ASSERT_EQUAL(!e4m::settings::check_psk(s), is_valid_sta_psk(s));
    }
  }
  for (size_t n = 0; n <= 70; ++n) {
    const std::string s(n, 'a');
    TEST_ASSERT_EQUAL(!e4m::settings::check_hostname(s), is_valid_hostname(s));
    TEST_ASSERT_EQUAL(!e4m::settings::check_psk(s), is_valid_sta_psk(s));
  }
}

void test_text_assign_bounds() {
  Text<4> t;
  TEST_ASSERT_TRUE(t.assign("abcd"));
  check_sv("abcd", t.view());
  TEST_ASSERT_FALSE(t.assign("abcde"));
  check_sv("abcd", t.view());  // unchanged on failure
  TEST_ASSERT_TRUE(t.assign(""));
  TEST_ASSERT_EQUAL_UINT32(0, t.view().size());
}

}  // namespace

void run_naming_tests() {
  RUN_TEST(test_setup_ap_ssid_uses_last_three_bytes_uppercase_padded);
  RUN_TEST(test_setup_ap_password_is_full_mac_lowercase_hex);
  RUN_TEST(test_default_hostname_is_lowercase_and_valid);
  RUN_TEST(test_hostname_validation_table);
  RUN_TEST(test_effective_hostname_falls_back_when_invalid_or_empty);
  RUN_TEST(test_sta_credential_validation_table);
  RUN_TEST(test_hostname_and_psk_rules_are_the_settings_rules);
  RUN_TEST(test_text_assign_bounds);
}
