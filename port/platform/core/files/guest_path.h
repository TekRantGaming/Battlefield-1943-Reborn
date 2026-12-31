// Guest path helpers of the files group (task T-0038).
//
// The game names files with Xbox paths such as GAME:\dist\xenon\config.zz. These helpers split, clean and
// compare such paths the way ReXGlue's string helpers do today (src/core/utf8.cpp of the SDK), so that our
// entries resolve every path to the same file and fail on the same paths. Guest paths are ASCII: the entries
// reject any other byte first (is_valid_path), so the comparisons here work on bytes.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace bf::platform::files {

// ASCII lower case of one byte. Bytes from 0x80 up are left alone, as ReXGlue's lower_ascii does.
char lower_ascii(char c);

// Byte for byte equal without regard to ASCII case. Lengths must match.
bool equal_case(std::string_view left, std::string_view right);

// True when text starts with prefix without regard to ASCII case. An empty prefix always matches.
bool starts_with_case(std::string_view text, std::string_view prefix);

// The path without leading and trailing spaces, tabs, carriage returns and line feeds (ReXGlue's trim).
std::string trim_path(std::string_view path);

// ReXGlue's IsValidPath of xboxkrnl_io.cpp: only bytes 32 to 126, none of " + , < > |, and the wildcards
// * and ? only in a pattern, where each * must be followed by a dot.
// The copy in xboxkrnl_io_info.cpp also refuses ; and =. that_of_info selects it (used for a rename target).
bool is_valid_path(std::string_view path, bool is_pattern, bool that_of_info = false);

// The parts between back or forward slashes, empty parts dropped.
std::vector<std::string_view> split_path(std::string_view path);

// The path without "." parts and with each ".." removing the part before it, unless that part ends in a
// colon (a device). A path that starts with a back slash keeps it. Parts are joined with back slashes.
std::string canonicalize_path(std::string_view path);

// Everything before the last part, using only the back slash as separator. Trailing separators are skipped
// first. When the base ends in a colon, the separator after it is kept ("GAME:\a" gives "GAME:\").
std::string find_base_path(std::string_view path);

// The last part, using only the back slash as separator, without trailing separators.
std::string find_name(std::string_view path);

// left and right joined by one back slash (none added when left ends in one, nothing when either is empty).
std::string join_path(std::string_view left, std::string_view right);

}  // namespace bf::platform::files
