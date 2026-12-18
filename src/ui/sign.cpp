#include "sign.h"

#include <stdio.h>
#include <string.h>

#ifdef ARDUINO
#include <mbedtls/md.h>
#endif

namespace sign {

#ifdef ARDUINO
bool hmacSha256(const char* key, const uint8_t* a, size_t an, const uint8_t* b, size_t bn, uint8_t out[32]) {
  mbedtls_md_context_t c;
  mbedtls_md_init(&c);
  const bool ok = mbedtls_md_setup(&c, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1) == 0 &&
                  mbedtls_md_hmac_starts(&c, (const uint8_t*)key, strlen(key)) == 0 &&
                  mbedtls_md_hmac_update(&c, a, an) == 0 && mbedtls_md_hmac_update(&c, b, bn) == 0 &&
                  mbedtls_md_hmac_finish(&c, out) == 0;
  mbedtls_md_free(&c);
  return ok;
}
#else
namespace {
struct Sha {
  uint32_t h[8];
  uint8_t buf[64];
  uint64_t total;
};
const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
    0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
    0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
    0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2};
uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
void block(Sha& s, const uint8_t* p) {
  uint32_t w[64], v[8];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
  for (int i = 16; i < 64; i++) {
    const uint32_t a = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const uint32_t b = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + a + w[i - 7] + b;
  }
  memcpy(v, s.h, sizeof v);
  for (int i = 0; i < 64; i++) {
    const uint32_t t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
    const uint32_t t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
    memmove(v + 1, v, 7 * sizeof *v);
    v[4] += t1;
    v[0] = t1 + t2;
  }
  for (int i = 0; i < 8; i++) s.h[i] += v[i];
}
void begin(Sha& s) {
  const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(s.h, iv, sizeof iv);
  s.total = 0;
}
void add(Sha& s, const uint8_t* p, size_t n) {
  for (; n; n--, p++) {
    s.buf[s.total++ % 64] = *p;
    if (s.total % 64 == 0) block(s, s.buf);
  }
}
void finish(Sha& s, uint8_t out[32]) {
  const uint64_t bits = s.total * 8;
  const uint8_t one = 0x80, zero = 0;
  add(s, &one, 1);
  while (s.total % 64 != 56) add(s, &zero, 1);
  for (int i = 7; i >= 0; i--) {
    const uint8_t b = (uint8_t)(bits >> (8 * i));
    add(s, &b, 1);
  }
  for (int i = 0; i < 32; i++) out[i] = (uint8_t)(s.h[i / 4] >> (24 - 8 * (i % 4)));
}
}  // namespace

bool hmacSha256(const char* key, const uint8_t* a, size_t an, const uint8_t* b, size_t bn, uint8_t out[32]) {
  uint8_t k[64] = {0}, pad[64], inner[32];
  const size_t kl = strlen(key);
  if (kl > 64) {  // a key longer than a block is hashed first
    Sha s;
    begin(s);
    add(s, (const uint8_t*)key, kl);
    finish(s, k);
  } else {
    memcpy(k, key, kl);
  }
  Sha s;
  for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
  begin(s);
  add(s, pad, 64);
  add(s, a, an);
  add(s, b, bn);
  finish(s, inner);
  for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
  begin(s);
  add(s, pad, 64);
  add(s, inner, 32);
  finish(s, out);
  return true;
}
#endif

bool request(const char* key, const char* path, uint32_t ts, char* out, size_t len) {
  const int n = snprintf(out, len, "%s%cts=%lu", path, strchr(path, '?') ? '&' : '?', (unsigned long)ts);  // "/keys" has no query yet
  if (n < 0 || (size_t)n + 3 + 32 >= len) return false;
  uint8_t mac[32];
  if (!hmacSha256(key, (const uint8_t*)out, (size_t)n, nullptr, 0, mac)) return false;
  memcpy(out + n, "&s=", 3);
  for (int i = 0; i < 16; i++) snprintf(out + n + 3 + 2 * i, 3, "%02x", mac[i]);
  return true;
}

bool replyOk(const char* key, const char* sig, int status, const char* body, size_t n, const char* mac) {
  if (strlen(mac) != 32 || strlen(sig) != 32) return false;
  char head[48];
  const int h = snprintf(head, sizeof head, "%.32s\n%d\n", sig, status);
  uint8_t m[32];
  if (h < 0 || (size_t)h >= sizeof head || !hmacSha256(key, (const uint8_t*)head, (size_t)h, (const uint8_t*)body, n, m)) return false;
  char want[33];
  for (int i = 0; i < 16; i++) snprintf(want + 2 * i, 3, "%02x", m[i]);
  uint8_t diff = 0;
  for (int i = 0; i < 32; i++) diff |= (uint8_t)(want[i] ^ mac[i]);
  return diff == 0;
}

bool replyTrusted(const char* key, const char* sig, int status, const char* body, size_t n, size_t bytes, const char* mac) {
  return (status == 403 && !mac[0]) || (n == bytes && replyOk(key, sig, status, body, n, mac));
}

}  // namespace sign
