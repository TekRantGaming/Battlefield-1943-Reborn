// The player's default.xex comes in, the game's program as it stands in the console's memory goes out. generate.py
// builds and runs this. The program's own loader does the work, and checks every page against the hashes that the
// file carries.
#include <bf/loader/xex.h>

#include <cstdio>
#include <string>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int main()
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::vector<unsigned char> file, part(1 << 16), image;
    while (const std::size_t count = std::fread(part.data(), 1, part.size(), stdin))
        file.insert(file.end(), part.begin(), part.begin() + static_cast<std::ptrdiff_t>(count));

    constexpr bf::loader::u32 kPageSize = 0x10000; // of the memory at 0x82000000
    bf::loader::XexHeader header;
    std::string error;
    if (!parse_xex(file.data(), file.size(), &header, &error) ||
        !read_image(header, file.data(), file.size(), kPageSize, &image, &error) ||
        !verify_pages(header, image.data(), image.size(), kPageSize, &error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    return std::fwrite(image.data(), 1, image.size(), stdout) == image.size() ? 0 : 1;
}
