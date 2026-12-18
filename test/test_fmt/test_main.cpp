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

static void test_total_and_dur_whole() {
  TEST_ASSERT_EQUAL_STRING("0", fmt::total(0));
  TEST_ASSERT_EQUAL_STRING("18", fmt::total(18));
  TEST_ASSERT_EQUAL_STRING("999", fmt::total(999));
  TEST_ASSERT_EQUAL_STRING("1.0K", fmt::total(1000));
  TEST_ASSERT_EQUAL_STRING("1.4K", fmt::total(1420));
  TEST_ASSERT_EQUAL_STRING("9.9K", fmt::total(9940));
  TEST_ASSERT_EQUAL_STRING("10K", fmt::total(10000));
  TEST_ASSERT_EQUAL_STRING("142K", fmt::total(142000));
  TEST_ASSERT_EQUAL_STRING("1.0M", fmt::total(1048576));
  TEST_ASSERT_EQUAL_STRING("12.4M", fmt::total(12400000));
  TEST_ASSERT_EQUAL_STRING("150M", fmt::total(150000000));
  TEST_ASSERT_EQUAL_STRING("1.5B", fmt::total(1.5e9f));
  TEST_ASSERT_EQUAL_STRING("no data", fmt::total(NAN));
  TEST_ASSERT_EQUAL_STRING("no data", fmt::total(INFINITY));
  TEST_ASSERT_EQUAL_STRING("150B", fmt::total(1.5e11f));
  TEST_ASSERT_EQUAL_STRING(">999B", fmt::total(1e30f));
  for (float x = 1; x < 1e15f; x *= 1.7f) TEST_ASSERT_TRUE(strlen(fmt::total(x)) <= 5);

  TEST_ASSERT_EQUAL_STRING("0s", fmt::durWhole(0));
  TEST_ASSERT_EQUAL_STRING("12s", fmt::durWhole(12.4f));
  TEST_ASSERT_EQUAL_STRING("59s", fmt::durWhole(59.4f));
  TEST_ASSERT_EQUAL_STRING("1m00s", fmt::durWhole(60));
  TEST_ASSERT_EQUAL_STRING("1m14s", fmt::durWhole(74));
  TEST_ASSERT_EQUAL_STRING("1h00m", fmt::durWhole(3600));
  TEST_ASSERT_EQUAL_STRING("2h05m", fmt::durWhole(7500));
  TEST_ASSERT_EQUAL_STRING("no data", fmt::durWhole(NAN));
}

static void hex(const uint8_t* b, int n, char* out) {
  for (int i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", b[i]);
}

static void test_sign() {
  uint8_t mac[32];
  char h[65];
  const char* m = "what do ya want for nothing?";  // RFC 4231 case 2
  TEST_ASSERT_TRUE(sign::hmacSha256("Jefe", (const uint8_t*)m, 10, (const uint8_t*)m + 10, strlen(m) - 10, mac));
  hex(mac, 32, h);
  TEST_ASSERT_EQUAL_STRING("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", h);
  // The same key, message and result as the bridge's selftest (signing()).
  char out[128];
  TEST_ASSERT_TRUE(sign::request("tok", "/act?k=aaaaaaaa&a=ok", 1700000000, out, sizeof out));
  TEST_ASSERT_EQUAL_STRING("/act?k=aaaaaaaa&a=ok&ts=1700000000&s=da79de76f9e130a3256dd57dfad5347e", out);
  TEST_ASSERT_FALSE(sign::request("tok", "/act?k=aaaaaaaa&a=ok", 1700000000, out, 60));  // does not fit
  // Reply MACs: the same vector as the bridge's reply_mac() check.
  const char* sig = "da79de76f9e130a3256dd57dfad5347e";
  const char* mac32 = "fc2d7d4051ceac410691e3c69de01b4d";
  TEST_ASSERT_TRUE(sign::replyOk("tok", sig, 200, "stopped 3", 9, mac32));
  TEST_ASSERT_FALSE(sign::replyOk("tok", sig, 403, "stopped 3", 9, mac32));   // status changed
  TEST_ASSERT_FALSE(sign::replyOk("tok", sig, 200, "stopped 4", 9, mac32));   // body changed
  TEST_ASSERT_FALSE(sign::replyOk("tok", sig, 200, "stopped 3", 8, mac32));   // body cut
  TEST_ASSERT_FALSE(sign::replyOk("tok", sig, 200, "stopped 3", 9, ""));      // no MAC
  TEST_ASSERT_FALSE(sign::replyOk("tok", sig, 200, "stopped 3", 9, "fc2d7d4051ceac410691e3c69de01b4e"));
  // Which replies are believed: every status with a MAC, the one without only for a bare 403.
  const char* bad = "fc2d7d4051ceac410691e3c69de01b4e";
  const char* mac409 = "6410a684eb168da2223e09454a234bad";  // the bridge's reply_mac for 409 "app changed"
  TEST_ASSERT_TRUE(sign::replyTrusted("tok", sig, 200, "stopped 3", 9, 9, mac32));
  TEST_ASSERT_FALSE(sign::replyTrusted("tok", sig, 200, "stopped 3", 9, 9, ""));
  TEST_ASSERT_TRUE(sign::replyTrusted("tok", sig, 409, "app changed", 11, 11, mac409));      // a 409 with its MAC
  TEST_ASSERT_FALSE(sign::replyTrusted("tok", sig, 409, "app changed", 11, 11, ""));     // a 409 without a MAC
  TEST_ASSERT_FALSE(sign::replyTrusted("tok", sig, 409, "app changed", 11, 11, bad));    // a 409 with a wrong one
  TEST_ASSERT_FALSE(sign::replyTrusted("tok", sig, 503, "laptop unseen", 13, 13, ""));
  TEST_ASSERT_TRUE(sign::replyTrusted("tok", sig, 403, "forbidden", 9, 9, ""));          // bare 403: the old wording
  TEST_ASSERT_FALSE(sign::replyTrusted("tok", sig, 403, "forbidden", 9, 9, bad));        // 403 with a wrong MAC
  TEST_ASSERT_FALSE(sign::replyTrusted("tok", sig, 200, "stopped 3", 8, 9, mac32));      // body cut
  TEST_ASSERT_FALSE(sign::replyOk("nope", sig, 200, "stopped 3", 9, mac32));  // wrong key
  TEST_ASSERT_FALSE(sign::replyOk("tok", "da79de76f9e130a3256dd57dfad5347f", 200, "stopped 3", 9, mac32));  // another request
  char longkey[100];  // longer than a block: hashed first
  memset(longkey, 'k', sizeof longkey - 1), longkey[99] = 0;
  TEST_ASSERT_TRUE(sign::request(longkey, "/agents?o=0&f=all", 1, out, sizeof out));
  TEST_ASSERT_EQUAL_STRING("/agents?o=0&f=all&ts=1&s=661b1a0bfb1f0afdb6b78ab6ec6f96bf", out);
  TEST_ASSERT_TRUE(sign::request("tok", "/keys", 1700000000, out, sizeof out));  // no query yet: "?ts=", not "&ts="
  TEST_ASSERT_EQUAL_STRING_LEN("/keys?ts=1700000000&s=", out, 22);
}

static void test_health_formatters() {
  constexpr float GiB = 1024.0f * 1024.0f * 1024.0f;
  TEST_ASSERT_EQUAL_STRING("0", fmt::bytes(0));
  TEST_ASSERT_EQUAL_STRING("512K", fmt::bytes(512.0f * 1024.0f));
  TEST_ASSERT_EQUAL_STRING("256M", fmt::bytes(256.0f * 1024.0f * 1024.0f));
  TEST_ASSERT_EQUAL_STRING("18.4G", fmt::bytes(18.4f * GiB));
  TEST_ASSERT_EQUAL_STRING("128G", fmt::bytes(128.0f * GiB));
  TEST_ASSERT_EQUAL_STRING("1.8T", fmt::bytes(1.8f * 1024.0f * GiB));
  TEST_ASSERT_EQUAL_STRING("no data", fmt::bytes(NAN));

  TEST_ASSERT_EQUAL_STRING("72\xC2\xB0" "C", fmt::temp(72.4f));
  TEST_ASSERT_EQUAL_STRING("no data", fmt::temp(NAN));

  TEST_ASSERT_EQUAL_STRING("<1m", fmt::uptime(42.0f));
  TEST_ASSERT_EQUAL_STRING("15m", fmt::uptime(900.0f));
  TEST_ASSERT_EQUAL_STRING("5h04m", fmt::uptime(5 * 3600.0f + 4 * 60.0f));
  TEST_ASSERT_EQUAL_STRING("4d12h", fmt::uptime((4 * 24 + 12) * 3600.0f));
  TEST_ASSERT_EQUAL_STRING("no data", fmt::uptime(NAN));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_speed);
  RUN_TEST(test_rate_has_no_suffix_when_missing);
  RUN_TEST(test_short_pct_tokens);
  RUN_TEST(test_durations);
  RUN_TEST(test_total_and_dur_whole);
  RUN_TEST(test_sign);
  RUN_TEST(test_health_formatters);
  return UNITY_END();
}
