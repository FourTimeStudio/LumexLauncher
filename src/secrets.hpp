// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Encryption of login tokens at rest.
//   Windows:       DPAPI (bound to your Windows user account, nothing stored by us).
//   Linux / macOS: ChaCha20-Poly1305 with a random master key. The key is kept in the OS keystore when there is one
//                  (Secret Service through `secret-tool` on Linux, Keychain on macOS), otherwise in <data>/.secret.key (0600);
//                  a key file left by an older version is moved into the keystore automatically.
//                  This stops tokens leaking through accounts.json alone (backups, sync folders, screenshots,
//                  sharing the data folder without the key), but not malware running as the same user.
#pragma once
#include <string>
#include "util.hpp"

namespace ftl {

// "" stays "". Otherwise "enc1:<method>:<base64>". Never throws; if encryption is impossible the plain text is
// returned unchanged (a working launcher beats a locked-out user).
std::string secret_protect(const std::string& plain);
// True and `plain` set on success. A value without the "enc1:" prefix is legacy plain text and returned as is.
// False for damaged data or a value encrypted on another machine / user.
bool secret_unprotect(const std::string& stored, std::string& plain);
bool secret_is_protected(const std::string& stored);
// Forgets the cached master key (tests).
void secret_reset_cache();

// exposed for tests
std::string base64_encode(const std::string& data);
bool base64_decode(const std::string& text, std::string& out);
std::string chacha20poly1305_seal(const std::string& key32, const std::string& nonce12, const std::string& aad, const std::string& plain);   // ciphertext || tag(16)
bool chacha20poly1305_open(const std::string& key32, const std::string& nonce12, const std::string& aad, const std::string& sealed, std::string& plain);

}  // namespace ftl
