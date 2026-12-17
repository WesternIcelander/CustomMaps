#pragma once

// Installs the hooks that make custom levels play as on PC. Call from the IL2CPP ready callback (main thread,
// before managed code). Returns the number of hooks that failed.
int gameplay_install_hooks(void);
