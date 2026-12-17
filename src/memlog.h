#pragma once

// Memory log: every MEMLOG_PERIOD_S seconds, one line with Unity's memory and the number of live textures, sprites and
// audio clips, to see what grows (e.g. over many levels). Main thread.
void memlog_tick(void);
