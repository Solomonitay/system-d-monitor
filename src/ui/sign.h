// Agent grid request signing (local addition). Pure: the clock and the key come in as arguments.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace sign {

// HMAC-SHA256 of a then b (b may be empty): mbedtls on the device, a small portable copy for the host tests.
// False if mbedtls failed; out is then not to be used.
bool hmacSha256(const char* key, const uint8_t* a, size_t an, const uint8_t* b, size_t bn, uint8_t out[32]);

// "/act?k=a&a=ok" -> "/act?k=a&a=ok&ts=1700000000&s=<32 hex>": the first 16 bytes of HMAC-SHA256(key, the
// text before "&s="). The bridge checks those bytes as sent, so nothing is re-encoded. False if it does not fit.
bool request(const char* key, const char* path, uint32_t ts, char* out, size_t len);

// True if mac (32 hex characters, the bridge's X-Mac) is the first 16 bytes of
// HMAC-SHA256(key, sig + "\n" + status + "\n" + body) for the request signature sig (32 hex), compared in constant time.
bool replyOk(const char* key, const char* sig, int status, const char* body, size_t n, const char* mac);

// Whether a reply that carried a status may be believed: any status, 409 and 503 included, needs a valid MAC over
// the whole body (n == bytes read). The one reply taken without a MAC is a 403 with no X-Mac at all (so the caller
// can distinguish "bridge: wrong token" from "bad reply"); callers MUST discard the body when mac is empty.
bool replyTrusted(const char* key, const char* sig, int status, const char* body, size_t n, size_t bytes, const char* mac);

}  // namespace sign
