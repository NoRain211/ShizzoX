#ifndef DOAXBV_RECOMP_AUTO_PLAYER_H
#define DOAXBV_RECOMP_AUTO_PLAYER_H

#include "runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Exhibition's character select also asks who plays the player's own girl:
   the player, or the CPU with one of the game's three attitudes; see
   auto_player.c. */
RecompFunction recomp_auto_player_lookup_manual(uint32_t guest_address);

#ifdef __cplusplus
}
#endif

#endif
