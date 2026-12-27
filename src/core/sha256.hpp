#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace hearthlink {

class Sha256 {
public:
    Sha256();
    void update(const uint8_t *data, size_t len);
    void update(std::string_view text);
    std::array<uint8_t, 32> finalize();

    static std::string hex(const std::array<uint8_t, 32> &digest);
    static std::string hash_bytes(const uint8_t *data, size_t len);
    static std::string hash_string(std::string_view text);
    static std::optional<std::string> hash_file(const std::string &path);

private:
    void transform(const uint8_t block[64]);

    uint32_t state_[8];
    uint64_t bit_len_ = 0;
    uint8_t buffer_[64]{};
    size_t buffer_len_ = 0;
};

} // namespace hearthlink
