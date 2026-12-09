#pragma once

#include <string>
#include <string_view>

// SHA-256 via OpenSSL EVP. Returns 64 lower-case hex characters.
namespace sha256
{
std::string hex(std::string_view data);

// Incremental hashing.
class Hasher
{
public:
    Hasher();
    ~Hasher();
    Hasher(const Hasher&) = delete;
    Hasher& operator=(const Hasher&) = delete;
    void update(std::string_view data);
    std::string finalHex();          // hex digest
    std::string finalRaw();          // 32 raw bytes
private:
    void* ctx_;
};
} // namespace sha256
