// AES 128 decryption and SHA1 for the loader (task T-0099). crypto.h says what each is for.
#include "crypto.h"

#include <cstring>

namespace bf::loader {
namespace {

// Multiplication in GF(2^8) with the AES polynomial x^8 + x^4 + x^3 + x + 1.
u8 gf_mul(u8 a, u8 b)
{
    u8 result = 0;
    while (b) {
        if (b & 1)
            result ^= a;
        const bool high = (a & 0x80) != 0;
        a = static_cast<u8>(a << 1);
        if (high)
            a ^= 0x1B;
        b >>= 1;
    }
    return result;
}

// The S box and its inverse, made from their definition (FIPS 197, 5.1.1) once, so no table is typed by hand.
struct Boxes {
    u8 sbox[256];
    u8 inverse[256];

    Boxes()
    {
        for (int x = 0; x < 256; ++x) {
            // The multiplicative inverse, with 0 for 0.
            u8 inv = 0;
            if (x) {
                for (int y = 1; y < 256; ++y) {
                    if (gf_mul(static_cast<u8>(x), static_cast<u8>(y)) == 1) {
                        inv = static_cast<u8>(y);
                        break;
                    }
                }
            }
            // The affine step.
            u8 s = inv;
            u8 r = inv;
            for (int i = 0; i < 4; ++i) {
                r = static_cast<u8>((r << 1) | (r >> 7));
                s ^= r;
            }
            s ^= 0x63;
            sbox[x] = s;
            inverse[s] = static_cast<u8>(x);
        }
    }
};

const Boxes &boxes()
{
    static const Boxes value;
    return value;
}

u32 sub_word(u32 w)
{
    const u8 *s = boxes().sbox;
    return (u32(s[(w >> 24) & 0xFF]) << 24) | (u32(s[(w >> 16) & 0xFF]) << 16) | (u32(s[(w >> 8) & 0xFF]) << 8) |
           u32(s[w & 0xFF]);
}

u32 rotate_left8(u32 w)
{
    return (w << 8) | (w >> 24);
}

u32 load(const u8 *p)
{
    return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
}

void store(u8 *p, u32 w)
{
    p[0] = static_cast<u8>(w >> 24);
    p[1] = static_cast<u8>(w >> 16);
    p[2] = static_cast<u8>(w >> 8);
    p[3] = static_cast<u8>(w);
}

// What one byte of the state gives to its whole column in a round of the inverse cipher: InvSubBytes and
// InvMixColumns together, one table for each row (FIPS 197, 5.3). Made once, as the boxes are. The game's program is
// 11 MB, and byte by byte its decryption took seconds of every start.
struct Columns {
    u32 row[4][256];

    Columns()
    {
        for (int x = 0; x < 256; ++x) {
            const u8 s = boxes().inverse[x];
            u32 w = (u32(gf_mul(s, 14)) << 24) | (u32(gf_mul(s, 9)) << 16) | (u32(gf_mul(s, 13)) << 8) |
                    u32(gf_mul(s, 11));
            for (int r = 0; r < 4; ++r) {
                row[r][x] = w;
                w = (w >> 8) | (w << 24);
            }
        }
    }
};

const Columns &columns()
{
    static const Columns value;
    return value;
}

u32 rotate_left(u32 x, int n)
{
    return (x << n) | (x >> (32 - n));
}

}  // namespace

Aes128Decrypt::Aes128Decrypt(const u8 key[16])
{
    // Key expansion, FIPS 197 5.2.
    for (int i = 0; i < 4; ++i) {
        round_keys_[i] = (u32(key[i * 4]) << 24) | (u32(key[i * 4 + 1]) << 16) | (u32(key[i * 4 + 2]) << 8) |
                         u32(key[i * 4 + 3]);
    }
    u8 rcon = 1;
    for (int i = 4; i < 44; ++i) {
        u32 temp = round_keys_[i - 1];
        if (i % 4 == 0) {
            temp = sub_word(rotate_left8(temp)) ^ (u32(rcon) << 24);
            rcon = gf_mul(rcon, 2);
        }
        round_keys_[i] = round_keys_[i - 4] ^ temp;
    }
    // The keys of the nine middle rounds go through InvMixColumns, so that they can be added after it (5.3.5). The
    // table undoes the S box first, so the box is put before it.
    const u8 *s = boxes().sbox;
    for (int i = 4; i < 40; ++i) {
        const u32 w = round_keys_[i];
        round_keys_[i] = columns().row[0][s[w >> 24]] ^ columns().row[1][s[(w >> 16) & 0xFF]] ^
                         columns().row[2][s[(w >> 8) & 0xFF]] ^ columns().row[3][s[w & 0xFF]];
    }
}

void Aes128Decrypt::decrypt_block(const u8 in[16], u8 out[16]) const
{
    // The equivalent inverse cipher, FIPS 197 5.3.5. A word is a column, its first row in the highest byte.
    // InvShiftRows: row r of column c comes from column c - r.
    const Columns &t = columns();
    u32 a[4], b[4];
    for (int c = 0; c < 4; ++c)
        a[c] = load(in + c * 4) ^ round_keys_[40 + c];
    for (int round = 9; round >= 1; --round) {
        for (int c = 0; c < 4; ++c)
            b[c] = t.row[0][a[c] >> 24] ^ t.row[1][(a[(c + 3) & 3] >> 16) & 0xFF] ^
                   t.row[2][(a[(c + 2) & 3] >> 8) & 0xFF] ^ t.row[3][a[(c + 1) & 3] & 0xFF] ^
                   round_keys_[round * 4 + c];
        std::memcpy(a, b, sizeof a);
    }
    const u8 *inv = boxes().inverse;
    for (int c = 0; c < 4; ++c)
        b[c] = ((u32(inv[a[c] >> 24]) << 24) | (u32(inv[(a[(c + 3) & 3] >> 16) & 0xFF]) << 16) |
                (u32(inv[(a[(c + 2) & 3] >> 8) & 0xFF]) << 8) | u32(inv[a[(c + 1) & 3] & 0xFF])) ^
               round_keys_[c];
    for (int c = 0; c < 4; ++c)
        store(out + c * 4, b[c]);
}

void aes128_cbc_decrypt(const u8 key[16], const u8 *in, std::size_t size, u8 *out)
{
    const Aes128Decrypt aes(key);
    u8 previous[16] = {};
    for (std::size_t n = 0; n + 16 <= size; n += 16) {
        u8 cipher[16];
        std::memcpy(cipher, in + n, 16);  // in and out may be the same buffer
        u8 plain[16];
        aes.decrypt_block(cipher, plain);
        for (int i = 0; i < 16; ++i)
            out[n + i] = plain[i] ^ previous[i];
        std::memcpy(previous, cipher, 16);
    }
}

void Sha1::reset()
{
    h_[0] = 0x67452301;
    h_[1] = 0xEFCDAB89;
    h_[2] = 0x98BADCFE;
    h_[3] = 0x10325476;
    h_[4] = 0xC3D2E1F0;
    buffered_ = 0;
    total_ = 0;
}

void Sha1::block(const u8 *data)
{
    u32 w[80];
    for (int i = 0; i < 16; ++i)
        w[i] = (u32(data[i * 4]) << 24) | (u32(data[i * 4 + 1]) << 16) | (u32(data[i * 4 + 2]) << 8) |
               u32(data[i * 4 + 3]);
    for (int i = 16; i < 80; ++i)
        w[i] = rotate_left(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    u32 a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4];
    const auto step = [&](int i, u32 f, u32 k) {
        const u32 t = rotate_left(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotate_left(b, 30);
        b = a;
        a = t;
    };
    for (int i = 0; i < 20; ++i)
        step(i, (b & c) | (~b & d), 0x5A827999);
    for (int i = 20; i < 40; ++i)
        step(i, b ^ c ^ d, 0x6ED9EBA1);
    for (int i = 40; i < 60; ++i)
        step(i, (b & c) | (b & d) | (c & d), 0x8F1BBCDC);
    for (int i = 60; i < 80; ++i)
        step(i, b ^ c ^ d, 0xCA62C1D6);
    h_[0] += a;
    h_[1] += b;
    h_[2] += c;
    h_[3] += d;
    h_[4] += e;
}

void Sha1::update(const void *data, std::size_t size)
{
    const u8 *p = static_cast<const u8 *>(data);
    total_ += size;
    if (buffered_) {
        const std::size_t take = size < 64 - buffered_ ? size : 64 - buffered_;
        std::memcpy(buffer_ + buffered_, p, take);
        buffered_ += take;
        p += take;
        size -= take;
        if (buffered_ < 64)
            return;
        block(buffer_);
        buffered_ = 0;
    }
    while (size >= 64) {
        block(p);
        p += 64;
        size -= 64;
    }
    std::memcpy(buffer_, p, size);
    buffered_ = size;
}

void Sha1::finish(u8 digest[20])
{
    const std::uint64_t bits = total_ * 8;
    const u8 pad = 0x80;
    update(&pad, 1);
    const u8 zero = 0;
    while (buffered_ != 56)
        update(&zero, 1);
    u8 length[8];
    for (int i = 0; i < 8; ++i)
        length[i] = static_cast<u8>(bits >> (56 - i * 8));
    update(length, 8);
    for (int i = 0; i < 5; ++i) {
        digest[i * 4] = static_cast<u8>(h_[i] >> 24);
        digest[i * 4 + 1] = static_cast<u8>(h_[i] >> 16);
        digest[i * 4 + 2] = static_cast<u8>(h_[i] >> 8);
        digest[i * 4 + 3] = static_cast<u8>(h_[i]);
    }
    reset();
}

}  // namespace bf::loader
