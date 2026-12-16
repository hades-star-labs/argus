#include "crypto.hpp"

#include "game.hpp"
#include "game_names.hpp"
#include "log.hpp"
#include "tap.hpp"

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>

#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>

namespace hades::pilot::crypto {

namespace {

namespace game = hades::game;

const game::ClassName Md5Helper{"Logic", "Logic", "MD5Helper"};
const game::MethodName GetMd5Hash{Md5Helper, "getMD5Hash", {"System.Byte[]"}};
const game::ClassName SymmetricalEncryption{"Logic", "Logic", "LogicSymmetricalEncryption"};
const game::MethodName Encrypt{SymmetricalEncryption, "Encrypt", 1};
const game::MethodName Decrypt{SymmetricalEncryption, "Decrypt", 1};
const game::FieldName EncryptionKey{SymmetricalEncryption, "Key"};
const game::FieldName EncryptionIv{SymmetricalEncryption, "IV"};
const game::MethodName RequestConnectionCallback{names::ClientApplication, "RequestConnectionCallback", 1};
const game::MethodName OnConnectionRequestSucceeded{names::ClientApplication, "OnConnectionRequestSucceeded", 2};
const game::FieldName CsvHashesField{names::ClientApplication, "m_csvHashes"};
const game::FieldName ServerConnectionField{names::ClientApplication, "m_serverConnection"};
const game::FieldName ServerIndexField{names::ClientApplication, "m_serverIndex"};
const game::FieldName ConnectionSucceeded{names::ClientApplication, "m_onConnectionSucceededCallback"};
const game::MethodName SendMessageToServer{names::ClientApplication, "SendMessageToServer", 1};
const game::ClassName CsvHashes{"Logic", "Logic", "CsvHashes"};
const game::MethodName OverallMd5{CsvHashes, "get_OverallMD5", 0};
const game::ClassName LogicVersion{"Logic", "Logic", "LogicVersion"};
const game::FieldName VersionMajor{LogicVersion, "MAJOR"};
const game::FieldName VersionMinor{LogicVersion, "MINOR"};
const game::ClassName RequestConnection{"Logic", "Logic", "LogicMessageRequestConnection"};
const game::FieldName RequestMajor{RequestConnection, "VersionMajor"};
const game::FieldName RequestMinor{RequestConnection, "VersionMinor"};
const game::FieldName RequestPublicKey{RequestConnection, "publicKey"};
const game::FieldName RequestOverallMd5{RequestConnection, "overallMD5"};
const game::ClassName ServerConnectionManager{"client_lib", "client_lib", "ServerConnectionManager"};
const game::FieldName EstablishedConnection{ServerConnectionManager, "m_establishedConnection"};
const game::FieldName ServerIndex{ServerConnectionManager, "ServerIndex"};
const game::ClassName ServerConnection{"client_lib", "client_lib", "ServerConnection"};
const game::MethodName SetEncryptionKey{ServerConnection, "SetEncryptionKey", 2};

std::runtime_error Failure(const std::string &what) { return std::runtime_error("OpenSSL: " + what + " failed"); }

struct KeyFree {
    void operator()(EVP_PKEY *key) const { EVP_PKEY_free(key); }
};
struct ContextFree {
    void operator()(EVP_PKEY_CTX *context) const { EVP_PKEY_CTX_free(context); }
};
struct CipherFree {
    void operator()(EVP_CIPHER_CTX *context) const { EVP_CIPHER_CTX_free(context); }
};

std::mutex keyLock;
std::unique_ptr<EVP_PKEY, KeyFree> currentKey;

// A big number's bytes, least significant first, as a CSP blob holds them, `size` long.
std::vector<uint8_t> LittleEndian(EVP_PKEY *key, const char *name, size_t size) {
    BIGNUM *number = nullptr;
    if (!EVP_PKEY_get_bn_param(key, name, &number)) throw Failure("reading the key");
    std::vector<uint8_t> bytes(size);
    int written = BN_bn2lebinpad(number, bytes.data(), (int)size);
    BN_free(number);
    if (written != (int)size) throw Failure("writing the key");
    return bytes;
}

void Put32(std::vector<uint8_t> &out, uint32_t value) {
    for (int i = 0; i < 4; i++) out.push_back((uint8_t)(value >> (8 * i)));
}

// ---- The hooks: called by the game's code in place of its own, in managed mode. A C++ exception must not reach the
// game's frames; a null return or nothing sent makes the game's connection fail as it would on a bad key.

void *originalMd5, *originalEncrypt, *originalDecrypt, *originalRequest, *originalSucceeded;

game::ByteArray *Md5Hook(game::ByteArray *bytes) {
    try {
        return game::NewBytes(Md5(game::Bytes(bytes)));
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: MD5 failed: ") + error.what());
        return nullptr;
    }
}

game::ByteArray *Transform(bool encrypt, game::Object *self, game::ByteArray *data) {
    try {
        std::vector<uint8_t> key = game::Bytes(EncryptionKey.Read<game::ByteArray *>(self));
        std::vector<uint8_t> iv = game::Bytes(EncryptionIv.Read<game::ByteArray *>(self));
        return game::NewBytes(Aes(encrypt, key, iv, game::Bytes(data)));
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: ") + (encrypt ? "encrypting" : "decrypting") +
                  " a message failed: " + error.what());
        return nullptr;
    }
}
// Only TcpConnection.GetSendStream encrypts, after the send gate allowed the message: its plain bytes are recorded
// here.
game::ByteArray *EncryptHook(game::Object *self, game::ByteArray *data) {
    try {
        tap::RecordSent(game::Bytes(data));
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: a sent message was not recorded: ") + error.what());
    }
    return Transform(true, self, data);
}
game::ByteArray *DecryptHook(game::Object *self, game::ByteArray *data) { return Transform(false, self, data); }

// ClientApplication.RequestConnectionCallback: the version, a new key's public half and the tables' checksum.
void RequestHook(game::Object *app, int) {
    try {
        game::Object *message = RequestConnection.Get().CreateNewObjectParameters();
        RequestMajor.Write(message, VersionMajor.Read<int32_t>(nullptr));
        RequestMinor.Write(message, VersionMinor.Read<int32_t>(nullptr));
        RequestPublicKey.Write(message, game::NewBytes(NewKeyBlob()));
        game::Object *hashes = CsvHashesField.Read<game::Object *>(app);
        RequestOverallMd5.Write(message, game::Run<game::ByteArray *>(OverallMd5, hashes));
        game::Run<void>(SendMessageToServer, app, message);
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: the connection request failed: ") + error.what());
    }
}

// ClientApplication.OnConnectionRequestSucceeded: the session key into the connection, then the game's callback.
void SucceededHook(game::Object *app, game::ByteArray *encryptedSessionKey, game::ByteArray *iv) {
    try {
        game::ByteArray *key = game::NewBytes(DecryptWithKey(game::Bytes(encryptedSessionKey)));
        game::Object *manager = ServerConnectionField.Read<game::Object *>(app);
        game::Object *connection = EstablishedConnection.Read<game::Object *>(manager);
        game::Run<void>(SetEncryptionKey, connection, key, iv);
        int serverIndex = ServerIndex.Read<int32_t>(nullptr);
        ServerIndexField.Write(app, serverIndex);
        // A closed instance delegate (System.Action`1<int>.Invoke): its target first, at +0x10, its code at +0x18.
        game::Object *callback = ConnectionSucceeded.Read<game::Object *>(app);
        if (!callback) throw std::runtime_error("no connection callback");
        auto *fields = reinterpret_cast<void **>(callback);
        reinterpret_cast<void (*)(void *, int)>(fields[3])(fields[2], serverIndex);
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: setting up the connection's encryption failed: ") + error.what());
    }
}

}  // namespace

std::vector<uint8_t> Md5(const std::vector<uint8_t> &bytes) {
    std::vector<uint8_t> digest(EVP_MAX_MD_SIZE);
    unsigned int size = 0;
    if (!EVP_Digest(bytes.data(), bytes.size(), digest.data(), &size, EVP_md5(), nullptr)) throw Failure("MD5");
    digest.resize(size);
    return digest;
}

std::vector<uint8_t> Aes(bool encrypt, const std::vector<uint8_t> &key, const std::vector<uint8_t> &iv,
                         const std::vector<uint8_t> &data) {
    const EVP_CIPHER *cipher = key.size() == 16   ? EVP_aes_128_cbc()
                               : key.size() == 24 ? EVP_aes_192_cbc()
                               : key.size() == 32 ? EVP_aes_256_cbc()
                                                  : nullptr;
    if (!cipher) throw std::runtime_error("an AES key of " + std::to_string(key.size()) + " bytes");
    if (iv.size() != 16) throw std::runtime_error("an AES IV of " + std::to_string(iv.size()) + " bytes");
    std::unique_ptr<EVP_CIPHER_CTX, CipherFree> context(EVP_CIPHER_CTX_new());
    if (!context || !EVP_CipherInit_ex(context.get(), cipher, nullptr, key.data(), iv.data(), encrypt ? 1 : 0)) {
        throw Failure("AES set-up");
    }
    std::vector<uint8_t> out(data.size() + 32);
    int written = 0, last = 0;
    if (!EVP_CipherUpdate(context.get(), out.data(), &written, data.data(), (int)data.size()) ||
        !EVP_CipherFinal_ex(context.get(), out.data() + written, &last)) {
        throw Failure(encrypt ? "AES encryption" : "AES decryption (padding)");
    }
    out.resize(written + last);
    return out;
}

std::vector<uint8_t> NewKeyBlob() {
    std::unique_ptr<EVP_PKEY, KeyFree> key(EVP_RSA_gen(1024));
    if (!key) throw Failure("RSA key generation");
    // PUBLICKEYBLOB, version 2, CALG_RSA_KEYX; "RSA1", bit length, public exponent; the modulus.
    std::vector<uint8_t> blob{0x06, 0x02, 0x00, 0x00, 0x00, 0xA4, 0x00, 0x00};
    Put32(blob, 0x31415352);
    Put32(blob, 1024);
    std::vector<uint8_t> exponent = LittleEndian(key.get(), OSSL_PKEY_PARAM_RSA_E, 4);
    blob.insert(blob.end(), exponent.begin(), exponent.end());
    std::vector<uint8_t> modulus = LittleEndian(key.get(), OSSL_PKEY_PARAM_RSA_N, 128);
    blob.insert(blob.end(), modulus.begin(), modulus.end());
    ::hades::game::LockGuard guard(keyLock);
    currentKey = std::move(key);
    return blob;
}

namespace {
std::vector<uint8_t> WithKey(bool encrypt, const std::vector<uint8_t> &data) {
    ::hades::game::LockGuard guard(keyLock);
    if (!currentKey) throw std::runtime_error("no RSA key yet");
    std::unique_ptr<EVP_PKEY_CTX, ContextFree> context(EVP_PKEY_CTX_new(currentKey.get(), nullptr));
    if (!context || (encrypt ? EVP_PKEY_encrypt_init(context.get()) : EVP_PKEY_decrypt_init(context.get())) <= 0 ||
        EVP_PKEY_CTX_set_rsa_padding(context.get(), RSA_PKCS1_PADDING) <= 0) {
        throw Failure("RSA set-up");
    }
    size_t size = 0;
    auto run = encrypt ? EVP_PKEY_encrypt : EVP_PKEY_decrypt;
    if (run(context.get(), nullptr, &size, data.data(), data.size()) <= 0) throw Failure("RSA");
    std::vector<uint8_t> out(size);
    if (run(context.get(), out.data(), &size, data.data(), data.size()) <= 0) throw Failure("RSA");
    out.resize(size);
    return out;
}
}  // namespace

std::vector<uint8_t> EncryptToKey(const std::vector<uint8_t> &data) { return WithKey(true, data); }
std::vector<uint8_t> DecryptWithKey(const std::vector<uint8_t> &data) { return WithKey(false, data); }

void Install() {
    game::HookAddress(GetMd5Hash, (void *)Md5Hook, &originalMd5);
    game::HookAddress(Encrypt, (void *)EncryptHook, &originalEncrypt);
    game::HookAddress(Decrypt, (void *)DecryptHook, &originalDecrypt);
    game::HookAddress(RequestConnectionCallback, (void *)RequestHook, &originalRequest);
    game::HookAddress(OnConnectionRequestSucceeded, (void *)SucceededHook, &originalSucceeded);
}

}  // namespace hades::pilot::crypto
