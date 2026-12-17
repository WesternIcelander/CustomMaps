#pragma once

// Installs the loader's game hooks. Call from the IL2CPP ready callback (main thread, before managed code).
// Returns the number of hooks that failed.
int levels_install_hooks(void);
