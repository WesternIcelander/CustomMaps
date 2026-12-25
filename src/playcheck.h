#pragma once
// Can this console play a difficulty of a custom map? Its required mods (_requirements) must be registered
// (custommaps_register_capability), and while the off-grid check is on (custommaps_set_off_grid_check) none of its
// notes, bombs or arc/chain heads may lie outside the 4x3 grid: those crash the PS4 game while the level loads.
// Used by Solo's Play button (levels.c) and by custommaps_can_play (custommaps.h). Any thread.

typedef struct PlayCheck {
    char file[256];    // the difficulty's beatmap file, as Info.dat names it
    char missing[256]; // required mods nobody registered, "A, B"
    int n_missing;
    int off_grid;      // notes off the grid; 0 while the check is off; -1 if the file couldn't be read or scanned
    int file_missing;  // the beatmap file doesn't exist
} PlayCheck;

// folder: the map's absolute folder; info: its Info.dat text. characteristic: serialized name ("Standard");
// difficulty: BeatmapDifficulty (Easy 0 .. ExpertPlus 4). Returns 0 with out filled, or -1 if Info.dat has no such
// difficulty (or doesn't parse). The off-grid scan of a beatmap file is cached by its path, size and mtime.
int playcheck_run(const char *folder, const char *info, const char *characteristic, int difficulty, PlayCheck *out);

// Call once in plugin_load.
void playcheck_init(void);
