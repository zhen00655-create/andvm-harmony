// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#ifdef __OHOS__
#include <CryptoArchitectureKit/crypto_digest.h>
#else
#include <openssl/evp.h>
#endif
namespace harmosail::aot {
using Hash = std::array<uint8_t, 32>;
class Sha256 {
public:
    Sha256() {
#ifdef __OHOS__
        valid_ = OH_CryptoDigest_Create("SHA256", &ctx_) == CRYPTO_SUCCESS;
#else
        ctx_ = EVP_MD_CTX_new();
        valid_ = ctx_ && EVP_DigestInit_ex(ctx_, EVP_sha256(), nullptr) == 1;
#endif
    }
    ~Sha256() {
#ifdef __OHOS__
        if (ctx_) OH_DigestCrypto_Destroy(ctx_);
#else
        EVP_MD_CTX_free(ctx_);
#endif
    }
    Sha256(const Sha256 &) = delete;
    Sha256 &operator=(const Sha256 &) = delete;
    bool update(const void *source, size_t size) {
        if (!valid_) return false;
#ifdef __OHOS__
        Crypto_DataBlob data{const_cast<uint8_t *>(static_cast<const uint8_t *>(source)), size};
        return valid_ = OH_CryptoDigest_Update(ctx_, &data) == CRYPTO_SUCCESS;
#else
        return valid_ = EVP_DigestUpdate(ctx_, source, size) == 1;
#endif
    }
    bool finish(Hash &result) {
        if (!valid_) return false;
#ifdef __OHOS__
        Crypto_DataBlob data{};
        bool ok = OH_CryptoDigest_Final(ctx_, &data) == CRYPTO_SUCCESS && data.len == result.size();
        if (ok) std::memcpy(result.data(), data.data, result.size());
        OH_Crypto_FreeDataBlob(&data);
        return ok;
#else
        unsigned bytes = 0;
        return EVP_DigestFinal_ex(ctx_, result.data(), &bytes) == 1 && bytes == result.size();
#endif
    }
private:
#ifdef __OHOS__
    OH_CryptoDigest *ctx_{};
#else
    EVP_MD_CTX *ctx_{};
#endif
    bool valid_{};
};
}
