#pragma once

#include <array>
#include <cstdint>

namespace guest {
template<class T>
struct Address {
    using Value = T;
    uint32_t address;
};

// ARM9 Task is seven words. Keep the layout type separate from the host task
// observer so changes to a host fixture cannot change guest memory addresses.
using TaskRecord = std::array<uint32_t,7>;
using TaskPool = std::array<TaskRecord,256>;

struct RomSymbols {
    Address<uint32_t> playerWork;
    Address<uint32_t> stageTimer;
    Address<uint32_t> objectClock;
    Address<TaskPool> tasks;
    Address<uint32_t> stageCamera;
    Address<uint32_t> stageSelection; // zone and act bytes
    Address<uint32_t> zoneEffects;
    Address<uint32_t> stageFlags;
};

inline constexpr RomSymbols usaRev0{
    {0x0236ac60}, {0x022c4580}, {0x022c4584}, {0x022b49a8},
    {0x0236aad8}, {0x022c457c}, {0x0236ac18}, {0x022c4578},
};
inline constexpr uint32_t stageRestart=2u; // StageRestart_Create
} // namespace guest
