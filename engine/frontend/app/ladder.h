// ladder.h — 1P GAME, a first version: a ladder of Smash 64 fights (offline). The menu is in shell.c, the fights in main.c.
#pragma once
#define LADDER_FIGHTERS 12
#define LADDER_FIGHTS 9
extern int ladder_first;   // testing: the fight to start at, 0 the first
extern int ladder_pick;    // the player's fighter (SSB64 kind)
extern int ladder_level;   // CPU level, 1..9
