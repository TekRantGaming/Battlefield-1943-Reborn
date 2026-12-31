// The functions exported by name.

#include "bf/runtime/hook.h"

namespace bf::runtime
{

std::vector<NamedFunction> &named_functions()
{
    static std::vector<NamedFunction> functions;
    return functions;
}

PPCFunc *find_named_function(const char *name)
{
    for (const NamedFunction &entry : named_functions())
        if (std::strcmp(entry.name, name) == 0)
            return entry.function;
    return nullptr;
}

} // namespace bf::runtime
