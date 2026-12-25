#pragma once

namespace objects {
enum class Lifecycle { Guest, Approach };

enum EventId : unsigned {
#define RUSH_EVENT(name,id,constructor,lifecycle) name=id,
#define RUSH_SHARED(name,id,slot)
#include "object_rules.def"
#undef RUSH_SHARED
#undef RUSH_EVENT
};

constexpr Lifecycle eventLifecycle(unsigned type) {
    switch(type) {
#define RUSH_EVENT(name,id,constructor,lifecycle) case id: return Lifecycle::lifecycle;
#define RUSH_SHARED(name,id,slot)
#include "object_rules.def"
#undef RUSH_SHARED
#undef RUSH_EVENT
    default: return Lifecycle::Guest;
    }
}

constexpr int sharedClockSlot(unsigned decoration) {
    switch(decoration) {
#define RUSH_EVENT(name,id,constructor,lifecycle)
#define RUSH_SHARED(name,id,slot) case id: return slot;
#include "object_rules.def"
#undef RUSH_SHARED
#undef RUSH_EVENT
    default: return -1;
    }
}
} // namespace objects
