#pragma once

// USA ARM9 task pool. The pause destructor also identifies the menu
// while its main function changes during the quit transition.
inline bool stage_pause_active() {
    uint32_t tasks[256][7];
    if (!bus_debug_copy(9, 0x022b49a8, reinterpret_cast<uint8_t*>(tasks), sizeof(tasks)))
        return false;
    for (const auto& task : tasks) {
        if (task[3] == 0x02055878 && !(task[5] & 1))
            return true;
    }
    return false;
}
