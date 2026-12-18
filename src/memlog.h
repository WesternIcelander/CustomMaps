#pragma once

// Memory log: every MEMLOG_PERIOD_S seconds, one line with Unity's memory, the number of live textures, sprites and
// audio clips, and the longest frame (with the number of frames over 50 ms), to see what grows (e.g. over many
// levels) and what stutters. Main thread.
void memlog_tick(void);
