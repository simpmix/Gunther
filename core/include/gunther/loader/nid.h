#pragma once

#include "gunther/common/types.h"

#include <string>
#include <vector>

namespace gunther {

// Authentic Orbis SHA-1 + suffix NID computation.
// Produces the standard 11-character Base64 NID string (with '/' replaced by '-').
std::string computeOrbisNid(const std::string& symbolName);
u64 computeOrbisNidValue(const std::string& symbolName);

// Pure C++20 SHA-1 helper (RFC 3174)
std::vector<u8> sha1Digest(const u8* data, std::size_t len);

} // namespace gunther
