// The pattern of NtQueryDirectoryFile (task T-0038). See wildcard.h.
#include "wildcard.h"

#include "guest_path.h"

namespace bf::platform::files {

void Wildcard::set(std::string_view pattern)
{
    pattern_ = pattern == "*.*" ? std::string_view() : pattern;
}

bool Wildcard::match(std::string_view name) const
{
    if (pattern_.empty())
        return true;
    size_t p = 0, n = 0;
    size_t star = std::string::npos;  // the last * passed, and where the name went on after it
    size_t after = 0;
    while (n < name.size()) {
        if (p < pattern_.size() && pattern_[p] == '*') {
            star = p++;
            after = n;
        } else if (p < pattern_.size() && (pattern_[p] == '?' || lower_ascii(pattern_[p]) == lower_ascii(name[n]))) {
            ++p;
            ++n;
        } else if (star != std::string::npos) {
            p = star + 1;
            n = ++after;  // the * takes one character more
        } else {
            return false;
        }
    }
    while (p < pattern_.size() && pattern_[p] == '*')
        ++p;
    return p == pattern_.size();
}

}  // namespace bf::platform::files
