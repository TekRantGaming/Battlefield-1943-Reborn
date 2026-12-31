// SDK 0.12's modules and interfaces (rex/module.h of SDK 0.12), as far as Reborn 0.4.8.7's code uses them. Task
// T-0243.
//
// A module is an object that serves interfaces by name and version. SDK 0.12 loads most of its modules from DLLs;
// Reborn's program registers its own in TitleApp::OnRegisterModules (dev_pad.cpp's scripted pad, developer builds
// only). Our layer loads no DLL: TitleApp connects and starts the registered modules and asks each for its drivers
// (driver.h). The names, versions and calls are SDK 0.12's, so Reborn's file builds unchanged.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "result.h"

namespace rex
{

namespace detail
{

// The qualified name of a type, from the compiler's text of a function template's signature (clang and GCC
// write "T = rex::IModule"). SDK 0.12 names its interfaces this way; ours must be the same text, since a module
// compares the name it is asked for with its own.
template <typename T>
constexpr std::string_view type_name()
{
    constexpr std::string_view signature = __PRETTY_FUNCTION__;
    constexpr std::string_view marker = "T = ";
    constexpr std::size_t begin = signature.find(marker) + marker.size();
    constexpr std::size_t end = signature.find_first_of(";]", begin);
    return signature.substr(begin, end - begin);
}

template <typename T>
inline constexpr auto kTypeNameChars = [] {
    constexpr std::string_view name = type_name<T>();
    std::array<char, name.size() + 1> chars{};
    for (std::size_t i = 0; i < name.size(); ++i)
        chars[i] = name[i];
    return chars;
}();

template <typename T>
inline constexpr const char *kTypeName = kTypeNameChars<T>.data();

} // namespace detail

// An interface's name and version, as a module lists what it serves.
struct InterfaceType
{
    const char *name;
    std::uint32_t version;
    bool is_private = false; // only a private factory finds it (SDK 0.12; never set here)
};

// What every interface derives from. Not copied.
class IInterface
{
public:
    IInterface() = default;
    IInterface(const IInterface &) = delete;
    IInterface &operator=(const IInterface &) = delete;
    virtual ~IInterface() = default;
};

// Opens the class of an interface and gives its name and version. The class is closed by the code that uses it,
// as with SDK 0.12's macro of the same name.
#define REX_DECLARE_INTERFACE(Name, version)                                                                        \
    class Name : public ::rex::IInterface                                                                          \
    {                                                                                                              \
    public:                                                                                                        \
        static constexpr ::rex::InterfaceType kInterface{::rex::detail::kTypeName<Name>, version};

// Finds the interfaces of the connected modules.
class IInterfaceFactory
{
public:
    virtual ~IInterfaceFactory() = default;
    virtual IInterface *Find(std::string_view name, std::uint32_t version) = 0;
    virtual std::vector<IInterface *> FindAll(std::string_view name, std::uint32_t version) = 0;

    template <typename T>
    T *Get()
    {
        return static_cast<T *>(Find(T::kInterface.name, T::kInterface.version));
    }
};

// SDK 0.12's module. TitleApp calls Connect, then Init; at the end Shutdown, then Disconnect.
REX_DECLARE_INTERFACE(IModule, 2)
    virtual std::string_view GetName() const = 0;
    virtual std::span<const InterfaceType> GetRequiredInterfaces() const { return {}; }
    virtual std::span<const InterfaceType> GetServedInterfaces() const { return {}; }
    virtual Result<void> Connect(IInterfaceFactory &factory) = 0;
    virtual void Disconnect() = 0;
    virtual Result<void> Init() = 0;
    virtual void Shutdown() = 0;
    // The interface of this name and version that the module serves, else null.
    virtual IInterface *QueryInterface(std::string_view name, std::uint32_t version)
    {
        (void)name;
        (void)version;
        return nullptr;
    }
};

// For a module's QueryInterface: the first of Interfaces whose name and version match, as the module's base.
template <typename... Interfaces, typename Module>
IInterface *FindModuleInterface(Module &module, std::string_view name, std::uint32_t version)
{
    IInterface *found = nullptr;
    ((!found && name == Interfaces::kInterface.name && version == Interfaces::kInterface.version
          ? (found = static_cast<Interfaces *>(&module))
          : nullptr),
     ...);
    return found;
}

namespace detail
{
template <typename... Interfaces>
struct ServedTypeList
{
    static constexpr InterfaceType kList[] = {Interfaces::kInterface...};
};
} // namespace detail

// The interface a module serves, by name and version: the module itself for IModule, else its QueryInterface.
inline IInterface *QueryModule(IModule &module, std::string_view name, std::uint32_t version)
{
    if (name == IModule::kInterface.name && version == IModule::kInterface.version)
        return &module;
    return module.QueryInterface(name, version);
}

} // namespace rex

namespace bf::reborn
{

// The interfaces of the modules connected so far, as the factory each next module's Connect gets (TitleApp). Reads
// the list it is given each time, so it sees the modules added later.
class ModuleFactory final : public rex::IInterfaceFactory
{
public:
    explicit ModuleFactory(const std::vector<rex::IModule *> &modules) : modules_(modules) {}

    rex::IInterface *Find(std::string_view name, std::uint32_t version) override
    {
        for (rex::IModule *module : modules_)
            if (rex::IInterface *found = rex::QueryModule(*module, name, version))
                return found;
        return nullptr;
    }

    std::vector<rex::IInterface *> FindAll(std::string_view name, std::uint32_t version) override
    {
        std::vector<rex::IInterface *> out;
        for (rex::IModule *module : modules_)
            if (rex::IInterface *found = rex::QueryModule(*module, name, version))
                out.push_back(found);
        return out;
    }

private:
    const std::vector<rex::IModule *> &modules_;
};

} // namespace bf::reborn

// In a module's class: the interfaces it serves besides IModule.
#define REX_MODULE_SERVES(...)                                                                                     \
    ::std::span<const ::rex::InterfaceType> GetServedInterfaces() const override                                   \
    {                                                                                                              \
        return ::rex::detail::ServedTypeList<__VA_ARGS__>::kList;                                                  \
    }
