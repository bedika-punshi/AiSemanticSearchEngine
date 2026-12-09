#include "util/Sha256.h"

#include <openssl/evp.h>

#include <stdexcept>

namespace sha256
{
Hasher::Hasher() : ctx_(EVP_MD_CTX_new())
{
    if (!ctx_ || EVP_DigestInit_ex(static_cast<EVP_MD_CTX*>(ctx_), EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("EVP sha256 init failed");
}

Hasher::~Hasher() { EVP_MD_CTX_free(static_cast<EVP_MD_CTX*>(ctx_)); }

void Hasher::update(std::string_view data)
{
    if (EVP_DigestUpdate(static_cast<EVP_MD_CTX*>(ctx_), data.data(), data.size()) != 1)
        throw std::runtime_error("EVP sha256 update failed");
}

std::string Hasher::finalRaw()
{
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    if (EVP_DigestFinal_ex(static_cast<EVP_MD_CTX*>(ctx_), md, &len) != 1)
        throw std::runtime_error("EVP sha256 final failed");
    return std::string(reinterpret_cast<char*>(md), len);
}

std::string Hasher::finalHex()
{
    static const char* digits = "0123456789abcdef";
    const std::string raw = finalRaw();
    std::string out;
    out.reserve(raw.size() * 2);
    for (unsigned char c : raw)
    {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
    return out;
}

std::string hex(std::string_view data)
{
    Hasher h;
    h.update(data);
    return h.finalHex();
}
} // namespace sha256
