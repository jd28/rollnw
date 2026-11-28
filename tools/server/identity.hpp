#pragma once

#include <filesystem>
#include <string>

namespace nw::server {

// Cold singleton operations: one operator-owned server key, independent of the
// module/world. Unencrypted Ed25519 PKCS#8 PEM, 1..4096 bytes. Creation never
// overwrites. Neither operation exposes private key bytes or authenticates peers.
// Fingerprint: SHA256:<lowercase hex> over DER SubjectPublicKeyInfo; empty on error.
bool create_identity_file(const std::filesystem::path& path,
    std::string& fingerprint, std::string& diagnostic);
bool read_identity_fingerprint(const std::filesystem::path& path,
    std::string& fingerprint, std::string& diagnostic);

} // namespace nw::server
