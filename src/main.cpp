#include "FlightResumeFix.h"
#include <Windows.h>
#undef ERROR
#include <array>
#include <cstring>

namespace
{
    constexpr std::uintptr_t kEntryRVA = 0x15915AF;
    constexpr std::array<unsigned char, 19> kEntryBytes{
        0x48,0x8B,0x05,0x2A,0x0E,0xC5,0x04,0x48,0x8B,0x88,
        0x08,0x02,0x00,0x00,0x33,0xFF,0x89,0x79,0x68
    };
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse)
{
    if (sfse->RuntimeVersion() != SFSE::RUNTIME_SF_1_16_244) {
        return false;
    }
    SFSE::Init(sfse, { .hook = false });
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::array<unsigned char, kEntryBytes.size()> actual{};
    SIZE_T bytes = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(base + kEntryRVA),
        actual.data(), actual.size(), &bytes) || bytes != actual.size() || actual != kEntryBytes) {
        REX::ERROR("Flight-control signature differs; plugin disabled.");
        return false;
    }
    std::int32_t displacement = 0;
    std::memcpy(&displacement, actual.data() + 3, sizeof(displacement));
    const auto managerSlot = base + kEntryRVA + 7 + displacement;
    return FlightResumeFix::Install(base, managerSlot);
}
