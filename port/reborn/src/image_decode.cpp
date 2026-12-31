// PNG pictures through stb_image. Static, so it does not meet Reborn's own copy.
#if defined(BF_REBORN_LAYER)

#include <bf/reborn/image_decode.h>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_NO_FAILURE_STRINGS
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunneeded-internal-declaration"
#endif
#include <stb_image.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

std::vector<std::uint8_t> rex::ui::DecodeImageRGBA(const std::uint8_t *data, std::size_t size, int &width,
                                                   int &height)
{
    width = height = 0;
    if (!data || !size)
        return {};
    int channels = 0;
    stbi_uc *pixels = stbi_load_from_memory(data, static_cast<int>(size), &width, &height, &channels, 4);
    if (!pixels)
    {
        width = height = 0;
        return {};
    }
    std::vector<std::uint8_t> out(pixels, pixels + static_cast<std::size_t>(width) * height * 4);
    stbi_image_free(pixels);
    return out;
}

#endif
