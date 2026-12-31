// The pattern of NtQueryDirectoryFile (task T-0038), with the meaning SDK 0.12 gives it (src/filesystem/wildcard.cpp):
// * stands for any run of characters, ? for exactly one, all others for themselves without regard to ASCII case. *.*
// means every name, also one without a dot, and so does an empty pattern. The SDK's three DOS wildcards < > and " are
// left out: the entry refuses a pattern with them first (is_valid_path).
#pragma once

#include <string>
#include <string_view>

namespace bf::platform::files {

class Wildcard {
public:
    void set(std::string_view pattern);
    bool match(std::string_view name) const;

private:
    std::string pattern_;  // empty: every name
};

}  // namespace bf::platform::files
