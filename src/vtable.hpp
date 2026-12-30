// SPDX-License-Identifier: GPL-3.0-or-later
// C# calls a virtual or interface method through a table in the object's class. Each entry there is the
// compiled code's address followed by the method's MethodInfo.
#pragma once
#include <cstdint>

// Points every entry for `method` at `hook`. Returns what they pointed at, or null if there was none.
inline void* replaceTableEntries(uintptr_t* begin, uintptr_t* end, void const* method, void* original, void* hook) {
    void* found = nullptr;
    for (auto* p = begin; p + 1 < end; p++) {
        if (p[0] != reinterpret_cast<uintptr_t>(original) || p[1] != reinterpret_cast<uintptr_t>(method)) continue;
        __atomic_store_n(p, reinterpret_cast<uintptr_t>(hook), __ATOMIC_RELEASE);
        found = original;
    }
    return found;
}
