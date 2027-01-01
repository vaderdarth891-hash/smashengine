// ssb64_poly.h — the Fighting Polygons' data, shared by the rules (ssb64_game.c) and the models (no render headers).
#pragma once
#include "sm_types.h"
#include "gen/ssb64_data.h"

#define SSB64_COSTUME_POLY  14   // drawn as the Fighting Polygon of its kind (the 1P ladder)
// A Fighting Polygon's main file and its attributes' offset (ref: decomp ftdata.c dFTN*Data); kinds 0..11.
static inline void ssb64_poly_main(int kind, u32 *file, u32 *off)
{
    static const u32 kFile[12] = { llNMarioMainFileID, llNFoxMainFileID, llNDonkeyMainFileID, llNSamusMainFileID,
        llNLuigiMainFileID, llNLinkMainFileID, llNYoshiMainFileID, llNCaptainMainFileID, llNKirbyMainFileID,
        llNPikachuMainFileID, llNPurinMainFileID, llNNessMainFileID };
    static const u32 kOff[12] = { 0x298, 0x2A4, 0x298, 0x3BC, 0x298, 0x2D8, 0x2B8, 0x29C, 0x2C0, 0x2A8, 0x2A0, 0x2F0 };
    *file = kFile[kind], *off = kOff[kind];
}
