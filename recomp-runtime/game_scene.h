#ifndef DOAXBV_GAME_SCENE_H
#define DOAXBV_GAME_SCENE_H

#include "runtime.h"

RecompFunction recomp_game_scene_lookup_manual(uint32_t address);
void recomp_game_scene_draw(void);
void recomp_game_scenery_draw(void);
/* SwitchToFiber (0x0018305A) while the island map opens after the pool. */
RecompFunction recomp_game_map_entry_lookup_manual(uint32_t address);
void recomp_game_map_entry_yield(RecompFunction yield);
/* The opening movie owns presentation; display passes wait for its end. */
bool recomp_game_startup_movie_playing(void);

#endif
