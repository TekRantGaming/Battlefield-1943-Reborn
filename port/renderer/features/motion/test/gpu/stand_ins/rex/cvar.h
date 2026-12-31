// Stand in for ReXGlue's settings, for NativeXRenderer's dof.cpp in the test: a setting is a plain variable.
#pragma once
#include <string>

#define REXCVAR_DEFINE_STRING(name, value, group, text) std::string name = value
#define REXCVAR_GET(name) (name)
