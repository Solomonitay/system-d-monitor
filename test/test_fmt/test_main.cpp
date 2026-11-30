// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Number formatting (SPEC.md §5 "Number format").
#include <unity.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui/fmt.h"
#include "ui/sign.h"

void setUp() {}
void tearDown() {}

static void test_speed() {
  TEST_ASSERT_EQUAL_STRING("0.0", fmt::speed(0));
  TEST_ASSERT_EQUAL_STRING("100.9", fmt::speed(100.94f));
  TEST_ASSERT_EQUAL_STRING("999.9", fmt::speed(999.9f));
  TEST_ASSERT_EQUAL_STRING("1,000", fmt::speed(999.96f));
  TEST_ASSERT_EQUAL_STRING("1,331", fmt::speed(1331.2f));
  TEST_ASSERT_EQUAL_STRING("99,999", fmt::speed(99999.0f));
  TEST_ASSERT_EQUAL_STRING("120K", fmt::speed(120400.0f));
  TEST_ASSERT_EQUAL_STRING("1.20M", fmt::speed(1.2e6f));
  TEST_ASSERT_EQUAL_STRING("no data", fmt::speed(NAN));
}

static void test_rate_has_no_suffix_when_missing() {
  TEST_ASSERT_EQUAL_STRING("1,331/s", fmt::rate(1331));
  TEST_ASSERT_EQUAL_STRING("no data", fmt::rate(NAN));
}

static void test_short_pct_tokens() {
  TEST_ASSERT_EQUAL_STRING("6.8K", fmt::speedShort(6800));
  TEST_ASSERT_EQUAL_STRING("91.2", fmt::speedShort(91.2f));
  TEST_ASSERT_EQUAL_STRING("31.4%", fmt::pct(31.4f));
  TEST_ASSERT_EQUAL_STRING("0", fmt::tokens(0));
  TEST_ASSERT_EQUAL_STRING("21K", fmt::tokens(21000));
  TEST_ASSERT_EQUAL_STRING("329K", fmt::tokens(329253));
  TEST_ASSERT_EQUAL_STRING("1.0M", fmt::tokens(1048576));
}

static void test_durations() {
  TEST_ASSERT_EQUAL_STRING("312ms", fmt::dur(0.312f));
  TEST_ASSERT_EQUAL_STRING("1.85s", fmt::dur(1.85f));
  TEST_ASSERT_EQUAL_STRING("12.4s", fmt::dur(12.4f));
  TEST_ASSERT_EQUAL_STRING("1.2s", fmt::durShort(1.214f));
  TEST_ASSERT_EQUAL_STRING("no data", fmt::dur(NAN));
}

static void hex(const uint8_t* b, int n, char* out) {
  for (int i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", b[i]);
}

static void test_sign() {
  uint8_t mac[32];
  char h[65];
  const char* m = "what do ya want for nothing?";  // RFC 4231 case 2
  sign::hmacSha256("Jefe", (const uint8_t*)m, strlen(m), mac);
  hex(mac, 32, h);
  TEST_ASSERT_EQUAL_STRING("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", h);
  // The same key, message and result as the bridge's selftest (signing()).
  char out[128];
  TEST_ASSERT_TRUE(sign::request("tok", "/act?k=aaaaaaaa&a=ok", 1700000000, out, sizeof out));
  TEST_ASSERT_EQUAL_STRING("/act?k=aaaaaaaa&a=ok&ts=1700000000&s=da79de76f9e130a3256dd57dfad5347e", out);
  TEST_ASSERT_FALSE(sign::request("tok", "/act?k=aaaaaaaa&a=ok", 1700000000, out, 60));  // does not fit
  char longkey[100];  // longer than a block: hashed first
  memset(longkey, 'k', sizeof longkey - 1), longkey[99] = 0;
  TEST_ASSERT_TRUE(sign::request(longkey, "/agents?o=0&f=all", 1, out, sizeof out));
  TEST_ASSERT_EQUAL_STRING("/agents?o=0&f=all&ts=1&s=661b1a0bfb1f0afdb6b78ab6ec6f96bf", out);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_speed);
  RUN_TEST(test_rate_has_no_suffix_when_missing);
  RUN_TEST(test_short_pct_tokens);
  RUN_TEST(test_durations);
  RUN_TEST(test_sign);
  return UNITY_END();
}
