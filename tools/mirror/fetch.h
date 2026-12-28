// SPDX-License-Identifier: MIT
#pragma once
#include <string>

// One HTTP GET through the curl binary (no shell: fork + execvp, so a host name cannot inject anything).
// `token` is an optional Bearer token, passed to curl as an argument array element: it never appears
// in the URL, the command line as one string, or a log.
struct Reply {
  int curl_rc = -1;    // curl's exit status; 0 = a reply arrived. -1: curl could not be run
  int status = 0;      // HTTP status, 0 if none
  std::string server;  // "Server:" header
  std::string mac;     // "X-Mac:" header
  std::string paused;  // "X-SDM-Paused:" header, "" if none
  std::string body;
  bool ok() const { return curl_rc == 0 && status == 200; }
};

// url like "http://100.88.219.66:30002/metrics". timeout_s caps the whole request. Never throws.
Reply httpGet(const std::string& url, int timeout_s, const std::string& token = "");

// Short reason for the footer, as the board words it: "dns", "refused", "timeout", "http 404", "no reply".
// Empty if r.ok().
std::string describeReply(const Reply& r);
