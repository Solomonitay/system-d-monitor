// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <stddef.h>
#include <stdint.h>

// Minimal HTTP/1.0 GET that streams the body to a callback (SPEC.md §4.2):
// HTTP/1.0 + Connection: close means no chunked encoding, and nothing is
// buffered beyond 512 bytes at a time.
namespace http {

enum class Err : uint8_t { OK, DNS, CONNECT, TIMEOUT, STATUS, BAD_RESPONSE };

struct Result {
  Err err = Err::OK;
  int status = 0;        // HTTP status code
  char server[24] = "";  // "Server:" response header
  char mac[33] = "";     // "X-Mac:" response header (the bridge's reply MAC), "" if none
  char ip[16] = "";      // the address the host name resolved to
  size_t bytes = 0;      // body bytes delivered
  uint32_t ms = 0;       // total time
};

// A reply that closed before its Content-Length arrived is cut short: not a complete body.
inline bool bodyShort(long content_length, size_t bytes) { return content_length >= 0 && (long)bytes < content_length; }

using Sink = void (*)(const char* data, size_t len, void* ctx);

// error_body: also deliver the body of a non-200 reply (err stays STATUS).
// max_ms caps the whole request; a non-empty token is sent as
// "Authorization: Bearer <token>".
Result get(const char* host, uint16_t port, const char* path, Sink sink, void* ctx,
           uint32_t connect_ms, uint32_t read_ms, bool error_body = false,
           uint32_t max_ms = 5000, const char* token = nullptr);

// Short reason for the footer: "dns gpu-box.lan", "refused", "timeout", "http 503", …
void describe(const Result& r, const char* host, char* out, size_t len);

}  // namespace http
