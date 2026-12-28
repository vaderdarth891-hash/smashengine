// bakecells.h — the select screen's finished baked portraits kept between runs (app/bakedart.c; FRONTEND §3.13
// "Baked portraits"), so the screen shows every fighter's baked portrait from its first frame instead of compositing
// them again from the bakes (import/bakeport.h) one by one.
//
// One pack in the import cache ("ui/bakecells/cells", sm_cache.h: atomic, checksummed, off with --no-cache): every
// picture the app composited lately (cells, BAKEDART_CELL_W x _H, and the players' full portraits), premultiplied
// RGBA level 0 (mipmaps are made again on upload), each row delta-filtered and deflated, with the bake's meta the
// select screen reads (its size, camera, rects, pose). A picture is named by a key (bakecells_key) folding in
// everything that makes it: the bake's own cache key (the game image, the pack and slot, the pose and camera, the label
// taxonomy, the quality, BAKEPORT_VERSION), the crop and the outline (a cell) or the outline (a full portrait), the
// light preset (game-lit: that game's light and look), the look's composite-time keys, the theme's costume rules
// (themed pictures only), the size and BAKECELLS_VERSION. A change in any of them names other pictures: only the
// pictures it affects are composited again, and the old ones age out (BAKECELLS_PER_SLOT per costume, BAKECELLS_MAX
// bytes in all, the least recently used first). A bake known not to exist is kept as a marker (w = h = 0), so the
// screen shows that fighter's official art at once (and checks again in the background).
//
// GPU-free and single-threaded (the app guards a BakeCells with its own lock). Presentation only: nothing here reaches
// the sim, the session or netplay.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "bakeport.h"

#define BAKECELLS_VERSION 19u                  // bump whenever the composite's pixels change (bakedart.c's shaders) or the meta does (18: feet_x)
#define BAKECELLS_PER_SLOT 3                  // pictures kept per costume and kind (a theme switch back stays instant)
#define BAKECELLS_MAX ((size_t)80 << 20)      // compressed bytes in all

enum { BAKECELL_CELL, BAKECELL_FULL, BAKECELL_POP };   // POP: a cell's pop-out (bakeport_popout: the figure's pop-out pixels alone, the cell's window)

// What a picture is made from (bakecells_key). Fields that don't apply are ignored (crop for a full portrait, rules
// unless themed, game_light unless light is BAKE_LIGHT_GAME).
typedef struct BakeCellInputs {
    u64 bake;                  // the bake: bakecells_bake_id of its cache key
    u8 what;                   // BAKECELL_*
    u32 w, h;                  // the picture's size
    const BakeSpec *spec;      // its crop (anchor, zoom, offset, head, crop_zoom, crop_offset) and silhouette_outline
    s32 light;                 // BAKE_LIGHT_*
    u64 game_light;            // light == BAKE_LIGHT_GAME: the game's reference light and look (bakedart's hash)
    u64 look;                  // the look's composite-time keys (css_look_bake_hash)
    bool themed;               // the theme costume: costume 0 under the rules
    u64 rules;                 // bakecells_rules_hash of the theme's rules (0: none, the costume as it is)
    f32 tilt;                  // the select screen's rows' tilt (degrees; CssLattice.tilt): the cell is cropped along them
    f32 aspect;                // the cells' aspect (CssLattice.tune.aspect; 0 or CSS_CELL_ASPECT: the default): the crop's shape
} BakeCellInputs;

u64 bakecells_bake_id(const SmCacheKey *k);
u64 bakecells_rules_hash(const SkRule *rules, s32 n);
u64 bakecells_key(const BakeCellInputs *in);
// The marker of a bake that isn't there.
u64 bakecells_missing_key(u64 bake);

// The bake's meta a picture carries (BakedTex's fields).
typedef struct BakeCellMeta {
    u32 bake_w, bake_h;
    f32 view[16], proj[16];
    f32 head[4], body[4];
    f32 feet_x;                // BakePortrait.feet_x (the feet's middle; < 0 none)
    f32 cell[4];               // the cell's crop in the bake
    f32 pop[4];                // the pop-out's rect in the bake (bakeport_popout; all 0: none, the cell's window the edge expansion's)
    u8 head_method;
    char pose[96];
    u64 bake_stamp;            // the bake's file when the picture was made (the app's: its size and time)
} BakeCellMeta;

typedef struct BakeCell {
    u64 key;
    u64 slot;                  // the costume and kind it shows (BAKECELLS_PER_SLOT apply per slot)
    u64 used;                  // run << 32 | order: the least recently used go first
    u32 w, h;                  // 0 x 0: the bake-missing marker
    BakeCellMeta meta;
    u8 *z;                     // the pixels, filtered and deflated (owned)
    u32 zlen;
} BakeCell;

typedef struct BakeCells {
    BakeCell *e;
    s32 n, cap;
    u32 run;                   // this run's number (one more than the newest in the pack)
    u32 seq;
    size_t bytes;              // the pixels' compressed bytes
} BakeCells;

void bakecells_init(BakeCells *c);
void bakecells_free(BakeCells *c);
// The pack's payload and back (parse: false if malformed, c left empty). Parsing sets run past the newest entry.
bool bakecells_parse(BakeCells *c, const u8 *p, size_t n);
void bakecells_write(const BakeCells *c, SmWriter *w);
// The pack in the import cache (load: false when there is none or it is damaged; save: false on an I/O failure).
bool bakecells_load(BakeCells *c);
bool bakecells_save(const BakeCells *c);
// The entry with this key (-1 none).
s32 bakecells_find(const BakeCells *c, u64 key);
// Marks entry i used this run.
void bakecells_touch(BakeCells *c, s32 i);
// Picture bytes (w * h * 4) to a BakeCell's z and back.
bool bakecells_encode(const u8 *px, u32 w, u32 h, u8 **z, u32 *zlen);
bool bakecells_decode(const BakeCell *e, u8 *px);
// Adds an entry (taking its z; an entry with the same key is replaced), used this run, then ages out the least
// recently used past BAKECELLS_PER_SLOT in its slot and BAKECELLS_MAX in all.
void bakecells_put(BakeCells *c, BakeCell *e);
// Removes the entry with this key (true if there was one).
bool bakecells_remove(BakeCells *c, u64 key);
