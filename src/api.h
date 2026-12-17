#pragma once
// The exports for other plugins (custommaps.h) that aren't part of a feature file: map hashes, JSON, SHA-1.

#include "library.h"

// Call once in plugin_load, before any other plugin can call in.
void api_init(void);
// The library changed (main thread): custommaps_has_hash answers from it from now on.
void api_set_library(const Library *lib);

// 1 if a plugin registered this capability (custommaps_register_capability). Any thread.
int api_has_capability(const char *name);
