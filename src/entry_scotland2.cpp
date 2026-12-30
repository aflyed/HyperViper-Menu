// SPDX-License-Identifier: GPL-3.0-or-later
// Entry point for a game patched with the scotland2 mod loader.
#include <dlfcn.h>

#include <cstddef>
#include <cstdint>

#include "game.hpp"
#include "log.hpp"
#include "mod.hpp"

#define EXPORT extern "C" __attribute__((visibility("default")))

// From scotland2 0.1.7 (shared/modloader.h).
struct CModInfo { char const* id; char const* version; uint64_t version_long; };
extern "C" void* modloader_libil2cpp_handle;

// From Flamingo 1.2.1 (shared/capi.h).
struct FlamingoInstallationResult { int result; void* value; };
extern "C" FlamingoInstallationResult flamingo_install_hook_no_name(void* hook, uint32_t* target,
                                                                    void** orig);
extern "C" void flamingo_format_error(void* error, char* buffer, size_t size);

namespace {

void (*originalLateUpdate)(void* self, void const* method);
void lateUpdateHook(void* self, void const* method) {
    beforeMovement();
    originalLateUpdate(self, method);
    modFrame();
}

}  // namespace

EXPORT void setup(CModInfo* info) noexcept {
    *info = {MOD_ID, MOD_VERSION, 1};
}

EXPORT void late_load() noexcept {
    if (!il2cpp::init([](char const* name) { return dlsym(modloader_libil2cpp_handle, name); }) || !game::init()) {
        LOGE("this game version doesn't match, so the mod is staying off (see errors above)");
        return;
    }
    auto r = flamingo_install_hook_no_name(reinterpret_cast<void*>(lateUpdateHook),
                                           static_cast<uint32_t*>(game::updateMethod()->methodPointer),
                                           reinterpret_cast<void**>(&originalLateUpdate));
    if (r.result != 0) {
        char message[256] = "";
        flamingo_format_error(r.value, message, sizeof message);
        LOGE("hook failed: %s", message);
        return;
    }
    LOGI("ready");
}
