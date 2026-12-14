#ifndef MISSION_PROFILE_H
#define MISSION_PROFILE_H

#include <stdint.h>

enum MissionPhase { UPDATE, TERRAIN, SCENERY, ENTITIES, SORTED_OBJECTS, WEATHER, HUD, DISPLAY, PHASES };

#ifdef MISSION_H2_PROFILE
void profile_begin(void);
void profile_mark(enum MissionPhase phase);
void profile_finish(void);
uint32_t profile_clock(void);
void profile_read(uint32_t start, uint32_t bytes);
#else
#define profile_begin() ((void)0)
#define profile_mark(phase) ((void)0)
#define profile_finish() ((void)0)
#endif

#endif
