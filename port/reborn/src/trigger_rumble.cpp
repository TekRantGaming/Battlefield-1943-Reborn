// The motors in an Xbox controller's triggers (trigger_rumble.h).
#if defined(BF_REBORN_LAYER)

#include <bf/reborn/trigger_rumble.h>

#if defined(_WIN32)

#include <windows.h>

#include <roapi.h>
#include <windows.gaming.input.h>
#include <winstring.h>
#include <wrl/client.h>

namespace bf::reborn
{
namespace
{

namespace gaming = ABI::Windows::Gaming::Input;
using Microsoft::WRL::ComPtr;
using Pads = __FIVectorView_1_Windows__CGaming__CInput__CGamepad;

class Xbox final : public TriggerRumble
{
public:
    Xbox()
    {
        // Loaded by name: these stand in no import table, so a Wine without them starts the program too.
        const HMODULE com = LoadLibraryExW(L"combase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!com)
            return;
        const auto begin = reinterpret_cast<decltype(&RoInitialize)>(reinterpret_cast<void *>(GetProcAddress(com, "RoInitialize")));
        const auto factory =
            reinterpret_cast<decltype(&RoGetActivationFactory)>(reinterpret_cast<void *>(GetProcAddress(com, "RoGetActivationFactory")));
        const auto text = reinterpret_cast<decltype(&WindowsCreateStringReference)>(
            reinterpret_cast<void *>(GetProcAddress(com, "WindowsCreateStringReference")));
        end_ = reinterpret_cast<decltype(&RoUninitialize)>(reinterpret_cast<void *>(GetProcAddress(com, "RoUninitialize")));
        if (!begin || !factory || !text || !end_)
            return;
        begun_ = SUCCEEDED(begin(RO_INIT_MULTITHREADED));
        HSTRING_HEADER header;
        HSTRING name = nullptr;
        const wchar_t *const of = RuntimeClass_Windows_Gaming_Input_Gamepad;
        if (SUCCEEDED(text(of, static_cast<UINT32>(wcslen(of)), &header, &name)))
            factory(name, __uuidof(gaming::IGamepadStatics), reinterpret_cast<void **>(all_.GetAddressOf()));
        if (all_)
        {
            ComPtr<Pads> first; // Windows begins to look for them with the first question
            all_->get_Gamepads(first.GetAddressOf());
        }
    }

    ~Xbox() override
    {
        all_.Reset();
        if (begun_)
            end_();
    }

    bool set(std::uint16_t low, std::uint16_t high, std::uint16_t left, std::uint16_t right) override
    {
        ComPtr<Pads> pads;
        ComPtr<gaming::IGamepad> pad;
        unsigned count = 0;
        if (!all_ || FAILED(all_->get_Gamepads(pads.GetAddressOf())) || !pads || FAILED(pads->get_Size(&count)) || count != 1 ||
            FAILED(pads->GetAt(0, pad.GetAddressOf())) || !pad)
            return false;
        const auto part = [](std::uint16_t motor) { return motor / 65535.0; };
        return SUCCEEDED(pad->put_Vibration({part(low), part(high), part(left), part(right)}));
    }

private:
    ComPtr<gaming::IGamepadStatics> all_;
    decltype(&RoUninitialize) end_ = nullptr;
    bool begun_ = false;
};

} // namespace

std::unique_ptr<TriggerRumble> xbox_trigger_rumble()
{
    return std::make_unique<Xbox>();
}

} // namespace bf::reborn

#else

std::unique_ptr<bf::reborn::TriggerRumble> bf::reborn::xbox_trigger_rumble()
{
    return nullptr;
}

#endif
#endif
