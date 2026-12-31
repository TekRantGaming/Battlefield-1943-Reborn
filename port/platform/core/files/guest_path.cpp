// Guest path helpers of the files group (task T-0038). See guest_path.h.
#include "guest_path.h"

namespace bf::platform::files {

char lower_ascii(char c)
{
    return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
}

bool equal_case(std::string_view left, std::string_view right)
{
    if (left.size() != right.size())
        return false;
    for (size_t i = 0; i < left.size(); ++i) {
        if (lower_ascii(left[i]) != lower_ascii(right[i]))
            return false;
    }
    return true;
}

bool starts_with_case(std::string_view text, std::string_view prefix)
{
    if (prefix.empty())
        return true;
    if (text.size() < prefix.size())
        return false;
    return equal_case(text.substr(0, prefix.size()), prefix);
}

std::string trim_path(std::string_view path)
{
    constexpr std::string_view space = " \t\r\n";
    const size_t first = path.find_first_not_of(space);
    if (first == std::string_view::npos)
        return std::string();
    const size_t last = path.find_last_not_of(space);
    return std::string(path.substr(first, last - first + 1));
}

bool is_valid_path(std::string_view path, bool is_pattern, bool that_of_info)
{
    bool got_asterisk = false;
    for (const char ch : path) {
        const unsigned char c = (unsigned char)ch;
        if (c <= 31 || c >= 127)
            return false;
        if (got_asterisk) {
            // ReXGlue: a * must be followed by a dot.
            if (c != '.')
                return false;
            got_asterisk = false;
        }
        switch (c) {
        case '"':
        case '+':
        case ',':
        case '<':
        case '>':
        case '|':
            return false;
        case ';':
        case '=':
            if (that_of_info)
                return false;
            break;
        case '*':
            if (!is_pattern)
                return false;
            got_asterisk = true;
            break;
        case '?':
            if (!is_pattern)
                return false;
            break;
        default:
            break;
        }
    }
    return true;
}

std::vector<std::string_view> split_path(std::string_view path)
{
    std::vector<std::string_view> parts;
    size_t start = 0;
    for (size_t i = 0; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '\\' || path[i] == '/') {
            if (i > start)
                parts.push_back(path.substr(start, i - start));
            start = i + 1;
        }
    }
    return parts;
}

std::string join_path(std::string_view left, std::string_view right)
{
    if (left.empty())
        return std::string(right);
    if (right.empty())
        return std::string(left);
    std::string out(left);
    if (out.back() != '\\')
        out += '\\';
    out += right;
    return out;
}

std::string canonicalize_path(std::string_view path)
{
    if (path.empty())
        return std::string();
    const bool rooted = path.front() == '\\';
    std::vector<std::string_view> parts = split_path(path);
    for (size_t i = 0; i < parts.size();) {
        if (parts[i] == ".") {
            parts.erase(parts.begin() + long(i));
        } else if (parts[i] == "..") {
            // ReXGlue keeps a device part ("GAME:") in front of a "..".
            if (i > 0 && parts[i - 1].back() != ':') {
                parts.erase(parts.begin() + long(i) - 1);
                --i;
            }
            parts.erase(parts.begin() + long(i));
        } else {
            ++i;
        }
    }
    std::string joined;
    for (const std::string_view part : parts)
        joined = join_path(joined, part);
    return rooted ? "\\" + joined : joined;
}

std::string find_base_path(std::string_view path)
{
    if (path.empty())
        return std::string();
    size_t i = path.size() - 1;
    while (path[i] == '\\') {
        if (i == 0)
            return std::string();
        --i;
    }
    while (path[i] != '\\') {
        if (i == 0)
            return std::string();
        --i;
    }
    const size_t separator = i;
    while (path[i] == '\\') {
        if (i == 0)
            return std::string();
        --i;
    }
    if (path[i] == ':')
        return std::string(path.substr(0, separator + 1));
    return std::string(path.substr(0, i + 1));
}

std::string find_name(std::string_view path)
{
    if (path.empty())
        return std::string();
    size_t i = path.size() - 1;
    while (path[i] == '\\') {
        if (i == 0)
            return std::string();
        --i;
    }
    const size_t end = i + 1;
    while (path[i] != '\\') {
        if (i == 0)
            break;
        --i;
    }
    if (path[i] == '\\')
        ++i;
    return std::string(path.substr(i, end - i));
}

}  // namespace bf::platform::files
