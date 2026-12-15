// The game's cryptography on NativeAOT. On Android the build's .NET cryptography runs through Java (JNI), which a
// process of its own does not have, so the game methods that use it run this program's code instead, on OpenSSL's
// libcrypto (Termux's, in the image):
//   - MD5Helper.getMD5Hash(byte[]): the data tables' checksums (CsvHashes), and Calculate32BitHash;
//   - LogicSymmetricalEncryption.Encrypt and Decrypt: AES in CBC mode with PKCS#7 padding, as Aes.Create's defaults,
//     with the object's Key and IV: every message after the handshake;
//   - ClientApplication.RequestConnectionCallback and OnConnectionRequestSucceeded: the handshake, as the game does it
//     (a new 1024-bit RSA key per connection, its public key sent as a CSP public key blob; the server's session key
//     back, encrypted to it with PKCS#1 v1.5 padding), the key kept here instead of in ClientRsaKey.
#pragma once

#include <cstdint>
#include <vector>

namespace hades::watcher::crypto {

// Hooks the methods above. Once, before any client is made.
void Install();

// The same operations, for the self-test.
std::vector<uint8_t> Md5(const std::vector<uint8_t> &bytes);
std::vector<uint8_t> Aes(bool encrypt, const std::vector<uint8_t> &key, const std::vector<uint8_t> &iv,
                         const std::vector<uint8_t> &data);
// A new RSA key, kept as the current one; its public key as a CSP public key blob.
std::vector<uint8_t> NewKeyBlob();
// Encrypted to the current key's public key, as the server does (for the self-test), and decrypted with it.
std::vector<uint8_t> EncryptToKey(const std::vector<uint8_t> &data);
std::vector<uint8_t> DecryptWithKey(const std::vector<uint8_t> &data);

}  // namespace hades::watcher::crypto
