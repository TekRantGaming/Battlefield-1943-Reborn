// Tests of the loader (task T-0099). Without arguments: the known answers of AES 128 and SHA1, and LZX streams
// made by hand. With the player's default.xex: the header, the image (decrypt, de-block, LZX) and the hash chain
// of every page run; --dump writes the image to a file. docs/loader.md has the commands.
#include <bf/loader/xex.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../src/crypto.h"
#include "../src/lzx.h"

using namespace bf::loader;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const std::string &what)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

std::vector<u8> from_hex(const char *s)
{
    std::vector<u8> out;
    while (s[0] && s[1]) {
        auto nib = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
        out.push_back(static_cast<u8>(nib(s[0]) * 16 + nib(s[1])));
        s += 2;
    }
    return out;
}

std::string to_hex(const u8 *p, std::size_t n)
{
    static const char d[] = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        s += d[p[i] >> 4];
        s += d[p[i] & 15];
    }
    return s;
}

bool read_file(const char *path, std::vector<u8> *out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
        return false;
    out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

void test_aes()
{
    // FIPS 197, appendix C.1.
    const auto key = from_hex("000102030405060708090a0b0c0d0e0f");
    const auto cipher = from_hex("69c4e0d86a7b0430d8cdb78070b4c55a");
    u8 plain[16];
    Aes128Decrypt(key.data()).decrypt_block(cipher.data(), plain);
    check(to_hex(plain, 16) == "00112233445566778899aabbccddeeff", "AES 128 known answer");
    // FIPS 197, appendix A.1 key with the NIST SP 800 38A CBC example (first two blocks).
    const auto key2 = from_hex("2b7e151628aed2a6abf7158809cf4f3c");
    const auto c2 = from_hex("7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2");
    // That example's start vector is 000102...0f; ours is zero, so XOR it into the first plain block.
    std::vector<u8> p2(32);
    aes128_cbc_decrypt(key2.data(), c2.data(), 32, p2.data());
    for (int i = 0; i < 16; ++i)
        p2[i] ^= static_cast<u8>(i);
    check(to_hex(p2.data(), 32) == "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51",
          "AES 128 CBC known answer");
    // In place.
    std::vector<u8> same(c2);
    aes128_cbc_decrypt(key2.data(), same.data(), 32, same.data());
    for (int i = 0; i < 16; ++i)
        same[i] ^= static_cast<u8>(i);
    check(same == p2, "AES 128 CBC in place");
}

void test_sha1()
{
    auto digest_of = [](const std::string &s) {
        Sha1 sha;
        sha.update(s.data(), s.size());
        u8 d[20];
        sha.finish(d);
        return to_hex(d, 20);
    };
    check(digest_of("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d", "SHA1 of abc");
    check(digest_of("") == "da39a3ee5e6b4b0d3255bfef95601890afd80709", "SHA1 of nothing");
    check(digest_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
              "84983e441c3bd26ebaae4aa1f95129e5e54670f1",
          "SHA1 of two blocks");
    std::string million(1000000, 'a');
    check(digest_of(million) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f", "SHA1 of a million a");
}

// A writer of LZX bits: 16 bit little endian words, first bit highest, as the decoder reads them.
struct BitWriter {
    std::vector<u8> out;
    u32 acc = 0;
    int n = 0;
    void put(u32 value, int bits)
    {
        for (int i = bits - 1; i >= 0; --i) {
            acc = (acc << 1) | ((value >> i) & 1);
            if (++n == 16) {
                out.push_back(static_cast<u8>(acc));
                out.push_back(static_cast<u8>(acc >> 8));
                acc = 0;
                n = 0;
            }
        }
    }
    void align()
    {
        if (n)
            put(0, 16 - n);
    }
};

void test_lzx_stored()
{
    // One stored block of 5 bytes, odd, so the decoder must skip a padding byte only if another block came.
    BitWriter w;
    w.put(0, 1);  // no E8 translation
    w.put(3, 3);  // uncompressed
    w.put(0, 16);
    w.put(5, 8);
    // Align: 1 + 3 + 24 = 28 bits, so 4 bits pad to 32.
    w.align();
    std::vector<u8> s = w.out;
    const u8 regs[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    s.insert(s.end(), regs, regs + 12);
    const char *text = "hello";
    s.insert(s.end(), text, text + 5);
    std::vector<u8> out(5);
    std::string error;
    const bool ok = lzx_decompress(s.data(), s.size(), out.data(), out.size(), 0x8000, &error);
    check(ok && std::memcmp(out.data(), "hello", 5) == 0, "LZX stored block: " + error);

    // Cut short by more than the two bytes of padding the format allows: must fail.
    std::vector<u8> cut(s.begin(), s.begin() + 8);
    check(!lzx_decompress(cut.data(), cut.size(), out.data(), out.size(), 0x8000, &error), "LZX cut stream fails");

    // A block of type 0 fails.
    BitWriter b;
    b.put(0, 1);
    b.put(0, 3);
    b.put(0, 24);
    b.align();
    check(!lzx_decompress(b.out.data(), b.out.size(), out.data(), out.size(), 0x8000, &error),
          "LZX block of type 0 fails");
}

void test_xex(const char *xex_path, const char *dump_path)
{
    std::vector<u8> file;
    if (!read_file(xex_path, &file)) {
        check(false, std::string("read ") + xex_path);
        return;
    }
    XexHeader h;
    std::string error;
    check(parse_xex(file.data(), file.size(), &h, &error), "parse: " + error);
    std::printf("module flags %08X, header %08X, image %08X at %08X, entry %08X, stack %08X, heap %08X\n",
                h.module_flags, h.header_size, h.image_size, h.base_address, h.entry_point, h.stack_size,
                h.default_heap_size);
    std::printf("encryption %u, compression %u, window %08X, %zu page runs, image flags %08X\n", h.encryption,
                h.compression, h.window_size, h.pages.size(), h.image_flags);
    if (h.has_tls)
        std::printf("TLS: %u slots, raw data %08X, size %08X, raw size %08X\n", h.tls.slot_count,
                    h.tls.raw_data_address, h.tls.data_size, h.tls.raw_data_size);
    if (h.has_execution_info)
        std::printf("title %08X, media %08X, version %08X, disc %u of %u\n", h.execution.title_id,
                    h.execution.media_id, h.execution.version, h.execution.disc_number, h.execution.disc_count);
    for (const auto &r : h.resources)
        std::printf("resource %s at %08X, %08X bytes\n", r.name.c_str(), r.address, r.size);
    for (const auto &l : h.imports)
        std::printf("import library %s, version %08X (min %08X), %zu records\n", l.name.c_str(), l.version,
                    l.version_min, l.records.size());

    // The heap of 0x80000000 to 0x8FFFFFFF has 64 KB pages.
    const u32 page_size = 0x10000;
    std::vector<u8> image;
    const bool read = read_image(h, file.data(), file.size(), page_size, &image, &error);
    check(read, "read image: " + error);
    if (!read)
        return;
    check(image.size() == h.image_size, "image size");
    check(verify_pages(h, image.data(), image.size(), page_size, &error), "page hashes: " + error);

    // One changed byte in the last page must break the chain, and one changed byte of the file's data must
    // break the hash of its compressed block.
    image.back() ^= 1;
    check(!verify_pages(h, image.data(), image.size(), page_size, &error), "a changed image fails the chain");
    image.back() ^= 1;
    std::vector<u8> broken(file);
    broken[h.header_size + 0x100] ^= 1;
    std::vector<u8> other;
    check(!read_image(h, broken.data(), broken.size(), page_size, &other, &error), "a changed file fails");

    Sha1 sha;
    sha.update(image.data(), image.size());
    u8 d[20];
    sha.finish(d);
    std::printf("image SHA1 %s\n", to_hex(d, 20).c_str());

    if (dump_path) {
        std::ofstream f(dump_path, std::ios::binary);
        f.write(reinterpret_cast<const char *>(image.data()), static_cast<std::streamsize>(image.size()));
        check(static_cast<bool>(f), std::string("write ") + dump_path);
    }
}

}  // namespace

int main(int argc, char **argv)
{
    test_aes();
    test_sha1();
    test_lzx_stored();
    const char *xex = nullptr;
    const char *dump = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--dump") && i + 1 < argc)
            dump = argv[++i];
        else
            xex = argv[i];
    }
    if (xex)
        test_xex(xex, dump);
    std::printf("loader_tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
