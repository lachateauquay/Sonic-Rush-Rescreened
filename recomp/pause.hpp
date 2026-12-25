#pragma once
#include "rom_symbols.hpp"

// USA ARM9 task pool. The pause destructor also identifies the menu
// while its main function changes during the quit transition.
inline bool stage_pause_active() {
    guest::TaskPool tasks;
    if (!bus_debug_copy(9, guest::usaRev0.tasks.address, reinterpret_cast<uint8_t*>(tasks.data()), sizeof(tasks)))
        return false;
    for (const auto& task : tasks) {
        if (task[3] == 0x02055878 && !(task[5] & 1))
            return true;
    }
    return false;
}
