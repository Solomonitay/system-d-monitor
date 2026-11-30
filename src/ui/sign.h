// Agent grid request signing (local addition). Pure: the clock and the key come in as arguments.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace sign {

// HMAC-SHA256: mbedtls on the device, a small portable copy for the host tests.
void hmacSha256(const char* key, const uint8_t* msg, size_t n, uint8_t out[32]);

// "/act?k=a&a=ok" -> "/act?k=a&a=ok&ts=1700000000&s=<32 hex>": the first 16 bytes of HMAC-SHA256(key, the
// text before "&s="). The bridge checks those bytes as sent, so nothing is re-encoded. False if it does not fit.
bool request(const char* key, const char* path, uint32_t ts, char* out, size_t len);

}  // namespace sign
