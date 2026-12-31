// The command line's rules, apart from the settings they set.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bf::reborn
{

enum class Option
{
    none,
    flag,  // a bool: takes no word
    value, // takes one
};

struct CommandLine
{
    // What to apply, in no order: a name is there once.
    std::vector<std::pair<std::string, std::string>> values;
    // The words no option took, in their order, "--" among them.
    std::vector<std::string> rest;
    // Set: the line is refused and values is empty.
    std::string error;
};

CommandLine read_command_line(const std::vector<std::string> &words,
                              const std::function<Option(std::string_view)> &kind_of);

// Whether Reborn's own program takes an option of this name for which ours has no setting: one of ReXGlue's or of
// NativeXRenderer's. It does nothing here, and a shortcut or a server's script that has it still starts the game.
bool option_of_old_runtime(std::string_view name);

} // namespace bf::reborn
