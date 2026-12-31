// BF_DEV_SCRIPTED=1 says that a script started the program: a test, by Reborn's tools/run_game.ps1 or one of our own. Such a
// program leaves the PC alone: no box, no dialog of the system, no setting of Windows, and never the files that whoever uses
// this PC has in their documents.
#pragma once

#include <cstdlib>

namespace bf::reborn
{

inline bool scripted_run()
{
    const char *const value = std::getenv("BF_DEV_SCRIPTED");
    return value && *value == '1';
}

} // namespace bf::reborn
