// For tests: the finished pictures as the window gets them, one right after the other, saved to a folder. It works for a
// window that nobody sees, whose content Windows does not give (scripts/r2d/pictures.py).
//
// BF_TEST_PICTURES=<folder>: while the file "take" lies there it is read, "<name> <count>", and deleted. The next
// <count> pictures are copied from the card and written when all are there, each as <name>_<number>_<width>x<height>.raw,
// four bytes a pixel as the swap chain has them.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "renderer/draw/src/session.h"

namespace bf::app::render
{

class TestPictures
{
  public:
    TestPictures()
    {
        const char *folder = std::getenv("BF_TEST_PICTURES");
        folder_ = folder ? folder : "";
    }

    // A buffer for this frame's picture, null when none is wanted. For Presenter::end.
    VkBuffer next(bf::render::draw::HostSession &session, u32 width, u32 height)
    {
        if (folder_.empty() || !(left_ || asked(session)))
            return VK_NULL_HANDLE;
        --left_;
        taken_.push_back({{}, width, height});
        if (!session.allocator().make_buffer(VkDeviceSize(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                             bf::render::backend::MemoryUse::kReadback, taken_.back().buffer))
        {
            taken_.pop_back();
            left_ = 0;
            return VK_NULL_HANDLE;
        }
        return taken_.back().buffer.handle;
    }

  private:
    struct Taken
    {
        bf::render::backend::Buffer buffer;
        u32 width, height;
    };

    // The pictures of the last order are written first.
    bool asked(bf::render::draw::HostSession &session)
    {
        if (!taken_.empty())
        {
            if (++since_ < 8)
                return false; // the card may still be at them
            session.device().wait_idle();
            for (std::size_t i = 0; i < taken_.size(); ++i)
            {
                Taken &t = taken_[i];
                session.allocator().invalidate(t.buffer.memory);
                const std::string size = std::to_string(t.width) + "x" + std::to_string(t.height);
                std::ofstream(folder_ / (name_ + "_" + std::to_string(i) + "_" + size + ".raw"), std::ios::binary)
                    .write(reinterpret_cast<const char *>(t.buffer.data()), std::streamsize(t.width) * t.height * 4);
                session.allocator().destroy(t.buffer);
            }
            taken_.clear();
            std::ofstream(folder_ / (name_ + ".done")) << "\n";
        }
        std::error_code error;
        const std::filesystem::path order = folder_ / "take";
        if (++looked_ % 8 || !std::filesystem::exists(order, error))
            return false;
        std::ifstream(order) >> name_ >> left_;
        std::filesystem::remove(order, error);
        since_ = 0;
        return left_ > 0;
    }

    std::filesystem::path folder_;
    std::string name_;
    int left_ = 0, since_ = 0;
    u32 looked_ = 0;
    std::vector<Taken> taken_;
};

} // namespace bf::app::render
