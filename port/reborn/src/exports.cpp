// The original behind each import that Reborn replaces.

#include <bf/reborn/exports.h>
#include <bf/runtime/hook.h>

PPCFunc *bf::reborn::original_export(const char *name)
{
    return bf::runtime::find_named_function(name);
}
