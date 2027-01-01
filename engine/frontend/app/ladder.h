// ladder.h — 1P GAME, a first version: a ladder of Smash 64 fights (offline). The menu is in shell.c, the fights in main.c.
#pragma once
#define LADDER_FIGHTERS 12
#define LADDER_FIGHTS 10
extern int ladder_first;   // testing: the fight to start at, 0 the first
extern int ladder_pick;    // the player's fighter (SSB64 kind)
extern int ladder_level;   // CPU level, 1..9
// The Yoshi Team's undefeated members (their colours, in order), drawn as stock icons at the top left; count 0: no team fight.
#define LADDER_YOSHIS 30   // room for the largest team; each entry is kind << 8 | costume
extern int ladder_yoshi_icon[LADDER_YOSHIS], ladder_yoshi_count;
extern int ladder_icon_kind;   // whose stock icons those are: 6 Yoshi, 8 Kirby
