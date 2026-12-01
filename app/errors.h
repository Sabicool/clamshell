// Plain-language versions of sync, sign-in and network errors.
//
// The engines report errors as the underlying library wrote them (Anki's
// Rust error debug text, curl codes, HTTP statuses). Those go to log.txt for
// bug reports; people see what plain_error makes of them.
#pragma once
#include <string>

// What to show for a network/sync error. endpoint is the server in use, so the
// message can name it. Unknown errors come back unchanged.
std::string plain_error(const std::string& raw, const std::string& endpoint);

// Tidies a typed server address: trims spaces, adds http:// when no scheme was
// given, and a trailing slash. Returns false (with why) when it can't be an address.
bool normalise_server_url(const std::string& typed, std::string& url, std::string& why);

// "192.168.1.20:8080" from "http://192.168.1.20:8080/"
std::string server_host(const std::string& endpoint);
