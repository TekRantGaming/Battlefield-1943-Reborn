// The platform layer's answer to an import that Reborn's own code replaces.
//
// Reborn defines __imp__<Name> and calls the runtime's answer from it. It found that answer by name in
// rexruntime.dll. With no such library, whoever binds the imports registers its answer under the same name
// (bf::runtime::named_functions), and Reborn's patched lookup finds it here.
#pragma once

#include <bf/runtime/function.h>

namespace bf::reborn
{
// Null when nobody registered the name. Reborn's callers test for null.
PPCFunc *original_export(const char *name);
} // namespace bf::reborn
