#pragma once

// Installs the mod menu's game hooks. Call from the IL2CPP ready callback (main thread, before managed code).
// Returns the number of hooks that failed.
int modmenu_install_hooks(void);
