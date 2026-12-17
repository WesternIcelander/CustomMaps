// The custom level loader's game hooks (H1-H6 in docs/ps4-custom-levels.md).

#include "levels.h"

#include <stdio.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "log.h"

typedef void (*method0_fn)(void *self, const MethodInfo *mi);

// --- H1: Custom Songs setting -------------------------------------------------------------------------------
// CustomLevelsSettingsAsyncInstaller.InstallBindings binds `new CustomLevelsSettings(_customLevelsEnabled)`
// (constructor inlined). On PS4 the flag comes from AppStaticSettingsSO.enableCustomLevels, which is 0. Solo's
// enableCustomLevels getter reads the bound settings, so setting the flag here enables the Custom Songs tab.

#define OFF_INSTALLER_CUSTOM_LEVELS_ENABLED 0x28 // bool CustomLevelsSettingsAsyncInstaller._customLevelsEnabled

static method0_fn orig_install_bindings;

static void hook_install_bindings(void *self, const MethodInfo *mi)
{
    uint8_t *flag = (uint8_t *)self + OFF_INSTALLER_CUSTOM_LEVELS_ENABLED;
    LOG("CustomLevelsSettingsAsyncInstaller.InstallBindings: _customLevelsEnabled %d -> 1", *flag);
    *flag = 1;
    orig_install_bindings(self, mi);
}

// ------------------------------------------------------------------------------------------------------------

static int hook_method(const char *ns, const char *klass, const char *method, int argc, void *replacement, void **orig)
{
    uintptr_t addr = bridge_method_addr(NULL, ns, klass, method, argc);
    if (!addr)
        return 1;
    char name[128];
    snprintf(name, sizeof(name), "%s::%s", klass, method);
    return hook_install(name, addr, replacement, orig) ? 0 : 1;
}

int levels_install_hooks(void)
{
    int failed = 0;
    failed += hook_method("", "CustomLevelsSettingsAsyncInstaller", "InstallBindings", 0, (void *)hook_install_bindings,
                          (void **)&orig_install_bindings);
    LOG("level hooks installed, %d failed", failed);
    return failed;
}
