#pragma once

// Installs the hooks that make custom levels play as on PC. Call from the IL2CPP ready callback (main thread,
// before managed code). Returns the number of hooks that failed.
int gameplay_install_hooks(void);
// 1 from a level's start until the game is back in the menu (other flows than Solo/Party: until the level detail view
// shows again, gameplay_note_menu). Main thread.
int gameplay_level_running(void);
void gameplay_note_menu(void);
