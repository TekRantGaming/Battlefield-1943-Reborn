// The interface bf1943_RegisterFunctions fills the function table through.
// The name and the namespace are part of the generated code's link names.
#pragma once

#include "function.h"

namespace rex::runtime
{

class IModuleRegistrar
{
public:
    virtual bool SetFunction(u32 guest_address, ::PPCFunc *func) = 0;

protected:
    ~IModuleRegistrar() = default;
};

} // namespace rex::runtime
