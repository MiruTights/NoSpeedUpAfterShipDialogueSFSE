#include "FlightResumeFix.h"
#include <Windows.h>
#undef ERROR
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>

namespace FlightResumeFix
{
namespace
{
    using Update = void (*)(void*);
    Update originalUpdate = nullptr;
    std::uintptr_t managerSlot = 0, dialogueSlot = 0;
    std::uintptr_t clockAddress = 0, rampRateAddress = 0, rampTargetAddress = 0;
    std::uintptr_t armedController = 0;
    bool wasShipDialogue = false, pending = false;
    std::chrono::steady_clock::time_point deadline;

    template<class T> bool Read(std::uintptr_t address, T& value)
    {
        SIZE_T n = 0;
        return address && ReadProcessMemory(GetCurrentProcess(),
            reinterpret_cast<const void*>(address), &value, sizeof(value), &n)
            && n == sizeof(value);
    }
    template<class T> bool Write(std::uintptr_t address, const T& value)
    {
        SIZE_T n = 0;
        return address && WriteProcessMemory(GetCurrentProcess(),
            reinterpret_cast<void*>(address), &value, sizeof(value), &n)
            && n == sizeof(value);
    }
    template<std::size_t N> bool Match(std::uintptr_t address,
        const std::array<unsigned char, N>& expected)
    {
        std::array<unsigned char, N> actual{};
        return Read(address, actual) && actual == expected;
    }
    std::uintptr_t Relative(std::uintptr_t instruction, int displacementOffset, int length)
    {
        std::int32_t displacement = 0;
        return Read(instruction + displacementOffset, displacement)
            ? instruction + length + displacement : 0;
    }
    // BSStringPool::Entry: external flag at +14, link at +8, inline text at +18.
    // Read bounded data instead of dereferencing an unverified raw pointer.
    std::string SelectedDialogue(std::uintptr_t model)
    {
        std::uintptr_t entry = 0;
        if (!Read(model + 0x678, entry)) { return {}; }
        for (int depth = 0; entry && depth < 8; ++depth) {
            std::uint8_t flags = 0;
            if (!Read(entry + 0x14, flags)) { return {}; }
            if (flags & 2) {
                if (!Read(entry + 8, entry)) { return {}; }
                continue;
            }
            std::uint32_t length = 0;
            if (!Read(entry + 8, length) || length >= 64) { return {}; }
            std::array<char, 64> text{};
            SIZE_T count = 0;
            if (!ReadProcessMemory(GetCurrentProcess(),
                reinterpret_cast<void*>(entry + 0x18), text.data(), length, &count)
                || count != length) { return {}; }
            return { text.data(), length };
        }
        return {};
    }
    void Reset()
    {
        armedController = 0;
        wasShipDialogue = pending = false;
    }
    void UpdateHook(void* self)
    {
        const auto controller = reinterpret_cast<std::uintptr_t>(self);
        std::uintptr_t manager = 0, currentController = 0, model = 0;
        std::uint8_t active = 0;
        const bool valid = Read(managerSlot, manager) && manager
            && Read(manager + 0x208, currentController) && currentController == controller
            && Read(dialogueSlot, model) && model && Read(model + 0x687, active);
        if (!valid) {
            Reset();
            originalUpdate(self);
            return;
        }
        if (active) {
            const auto selected = SelectedDialogue(model);
            if (selected == "ShipDialogueMenu") {
                armedController = controller;
                wasShipDialogue = true;
                pending = false;
            } else {
                Reset();
            }
            originalUpdate(self);
            return;
        }
        if (wasShipDialogue) {
            wasShipDialogue = false;
            pending = true;
            deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        }
        // Always run the original update, including all its normal control checks.
        originalUpdate(self);
        if (!pending) { return; }
        if (controller != armedController || std::chrono::steady_clock::now() > deadline) {
            Reset();
            return;
        }
        std::uint8_t flightReady = 0;
        if (!Read(controller + 0x7C, flightReady) || !flightReady) { return; }
        // +90 is the startup-ramp timestamp. The original update sets +68/+6C
        // to (now - timestamp) * rate until target/rate seconds have elapsed.
        // Mark that ramp complete ONCE, only after an observed ship dialogue.
        float now = 0, rate = 0, target = 0, oldStamp = 0;
        std::array<float, 2> before{};
        const bool readable = Read(clockAddress, now) && Read(rampRateAddress, rate)
            && Read(rampTargetAddress, target) && Read(controller + 0x90, oldStamp)
            && Read(controller + 0x68, before);
        pending = false;
        if (!readable || !std::isfinite(now) || !std::isfinite(rate)
            || !std::isfinite(target) || rate <= 0.000001f || rate > 1000.0f
            || target < 0.0f || target > 2.0f) {
            REX::WARN("FIX skipped: invalid ramp parameters.");
            Reset();
            return;
        }
        const float completedStamp = now - (target / rate + 1.0f);
        if (!std::isfinite(completedStamp) || now - completedStamp < target / rate) {
            REX::WARN("FIX skipped: ramp timestamp could not be represented safely.");
            Reset();
            return;
        }
        const std::array<float, 2> stopped{ 0.0f, 0.0f };
        if (!Write(controller + 0x90, completedStamp)) {
            REX::WARN("FIX skipped: ramp timestamp write failed.");
            Reset();
            return;
        }
        if (!Write(controller + 0x68, stopped)) {
            Write(controller + 0x90, oldStamp);
            Write(controller + 0x68, before);
            REX::ERROR("FIX failed to reset throttle; attempted to restore previous state.");
            Reset();
            return;
        }
        Reset();
    }
}

bool Install(std::uintptr_t base, std::uintptr_t controlsManagerSlot)
{
    // All addresses are for Steam 1.16.244.0. Refuse different code or another
    // mod's vtable hook, rather than guessing or overwriting an existing hook.
    constexpr std::array<unsigned char, 14> gate{
        0x48,0x8B,0x05,0xEC,0x82,0xF2,0x04,0x80,0xB8,0x87,0x06,0x00,0x00,0x00 };
    constexpr std::array<unsigned char, 25> ramp{
        0xC5,0xFA,0x10,0x05,0x7E,0x76,0xBB,0x04,0x40,0x84,0xF6,0x75,0x0C,
        0xC5,0xFA,0x11,0x87,0x90,0x00,0x00,0x00,0x4C,0x89,0x77,0x68 };
    constexpr std::array<unsigned char, 16> rampParameters{
        0xC5,0xFA,0x10,0x1D,0xF9,0xBD,0xC6,0x04,
        0xC5,0xFA,0x10,0x05,0x11,0xBF,0xC6,0x04 };
    const auto slot = base + 0x4C41AC8 + 10 * sizeof(std::uintptr_t);
    std::uintptr_t function = 0;
    if (!controlsManagerSlot || !Match(base + 0x12BA02D, gate)
        || !Match(base + 0x12BA0BE, ramp) || !Match(base + 0x12BA0DF, rampParameters)
        || !Read(slot, function) || function != base + 0x12B9DC0) {
        REX::WARN("FIX not installed: code or vtable signature differs. Plugin disabled.");
        return false;
    }
    managerSlot = controlsManagerSlot;
    dialogueSlot = Relative(base + 0x12BA02D, 3, 7);
    clockAddress = Relative(base + 0x12BA0BE, 4, 8);
    rampRateAddress = Relative(base + 0x12BA0DF, 4, 8);
    rampTargetAddress = Relative(base + 0x12BA0E7, 4, 8);
    originalUpdate = reinterpret_cast<Update>(function);
    const auto hook = reinterpret_cast<std::uintptr_t>(&UpdateHook);
    if (!REL::WriteSafeData(slot, hook)) {
        REX::ERROR("FIX not installed: could not replace the update vtable slot.");
        return false;
    }
    REX::INFO("Ship dialogue throttle fix loaded for Starfield 1.16.244.");
    return true;
}
}
