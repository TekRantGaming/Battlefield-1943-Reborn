// The two checks of the loader (task T-0099): AES 128 decryption in CBC mode with a zero start vector, as the
// Xbox 360 encrypts a title's image and its session key, and SHA1, which the image uses for the hash of every
// compressed block and of every run of pages. Written from FIPS 197 and FIPS 180. No library is used.
#pragma once

#include <cstddef>
#include <cstdint>

namespace bf::loader {

using u8 = std::uint8_t;
using u32 = std::uint32_t;

class Aes128Decrypt {
public:
    explicit Aes128Decrypt(const u8 key[16]);
    // One block of 16 bytes. in and out may be the same buffer.
    void decrypt_block(const u8 in[16], u8 out[16]) const;

private:
    u32 round_keys_[44];
};

// CBC with a start vector of zeros. size is rounded down to whole blocks; the bytes past the last whole block
// are not written, as ReXGlue's loop over whole blocks does not write them either.
void aes128_cbc_decrypt(const u8 key[16], const u8 *in, std::size_t size, u8 *out);

class Sha1 {
public:
    Sha1() { reset(); }
    void reset();
    void update(const void *data, std::size_t size);
    void finish(u8 digest[20]);

private:
    void block(const u8 *data);

    u32 h_[5];
    u8 buffer_[64];
    std::size_t buffered_ = 0;
    std::uint64_t total_ = 0;
};

}  // namespace bf::loader
