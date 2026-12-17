#pragma once

// Installs the loader's game hooks. Call from the IL2CPP ready callback (main thread, before managed code).
// Returns the number of hooks that failed.
int levels_install_hooks(void);

// Rescans the library and updates the Custom Levels list (step 11). Main thread only.
void levels_request_reload(const char *why);
