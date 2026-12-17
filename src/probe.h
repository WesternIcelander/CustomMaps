#pragma once

// Step 2: log-only hooks that answer the runtime questions in docs/ps4-custom-levels.md. Call from the
// IL2CPP ready callback. Returns the number of hooks that failed to install.
int probe_install_hooks(void);
