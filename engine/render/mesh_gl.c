// mesh_gl.c — the model pass, GL 3.3 core / GLES 3.0 (mesh.h). One shader source for every draw: the
// material is uniforms (combiner selectors or the stage program, colours, flags), the pose a
// bone-palette texture. Each material's structure is also compiled into a program of its own (the
// selectors as constants, "specialised programs" below), which draws it once built; the shared
// program draws it until then.
//
// The bone palette is an RGBA32F texture, 3 texels per bone (the Mat43's three columns), 512 bones a
// row, fetched with texelFetch: no uniform-array limits, and the same code runs on WebGL2.
//
// N64 draws: the combiner follows the RDP: colour = (A - B) * C + D per cycle, cycle 2 reading cycle
// 1's result as COMBINED (ssb64_gbi.c decodes the selectors into one index space). Noise is a
// constant 0.5, LOD fraction 0 (models are not mipmapped), the "shade" input is the vertex colour or
// one directional light plus ambient. Fog and coverage are not emulated (DESIGN §1.1 tier 2).
//
// RM_STAGED draws (GameCube/Wii): the stage program of rmodel.h, evaluated per pixel from uniform
// arrays. The two colour channels are per vertex, as GX lights them: channel 0 is white, the vertex
// colour, or the material ambient times the view's ambient plus one directional light; channel 1
// is a Blinn-Phong highlight with the material's shininess. Texture coordinates come from UV set
// 0/1 or the eye-space normal (reflection), through each map's 2x3 matrix.
#include "mesh.h"
#include "mesh_priv.h"
#include "meshwire.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx_gl.h"
#include "glcompile.h"
#include "sm_cache.h"
#include "skinbuild.h"
#include <SDL3/SDL.h>

#ifdef SM_GPU
// The gpu backend's twin (mesh_gpu.c) answers when the GL one is not the active backend (mesh_priv.h).
#define GPU_FWD(call) do { if (!gfx_gl_active) return call; } while (0)
#define GPU_FWDV(call) do { if (!gfx_gl_active) { call; return; } } while (0)
#else
#define GPU_FWD(call) ((void)0)
#define GPU_FWDV(call) ((void)0)
#endif

#define LUT_UNIT 12   // the view's colour grading LUT (MeshView.lut): a 3D texture
#define IBL_UNIT 13   // the view's reflection cube atlas (MeshView.ibl): a 2D texture
#define SHADOW_UNIT 14   // the view's sun shadow map (MeshView.shadow): a float 2D texture, fetched

MeshShared g_msh;   // (mesh_priv.h)

MeshLut *mesh_lut_create(const u8 *rgb, u32 n)
{
    GPU_FWD(mesh_gpu_lut_create(rgb, n));
    if (!gfx_gl_guard("mesh")) return NULL;
    if (!rgb || n < 2 || n > 64) return NULL;
    MeshLut *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    glGenTextures(1, &l->tex);
    glActiveTexture(GL_TEXTURE0 + LUT_UNIT);
    glBindTexture(GL_TEXTURE_3D, l->tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGB8, (GLsizei)n, (GLsizei)n, (GLsizei)n, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    return l;
}

MeshLut *mesh_ibl_create(const u8 *rgba, u32 w, u32 h)
{
    GPU_FWD(mesh_gpu_ibl_create(rgba, w, h));
    if (!gfx_gl_guard("mesh")) return NULL;
    if (!rgba || !w || !h) return NULL;
    MeshLut *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    glGenTextures(1, &l->tex);
    glActiveTexture(GL_TEXTURE0 + IBL_UNIT);
    glBindTexture(GL_TEXTURE_2D, l->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return l;
}

void mesh_lut_destroy(MeshLut *l)
{
    GPU_FWDV(mesh_gpu_lut_destroy(l));
    if (!l) return;
    glDeleteTextures(1, &l->tex);
    free(l);
}

#define BONE_UNIT 6   // texture units 0..3: maps; 4, 5: RM_PIXEL's normal and PRM maps; 6: the bone palette
#define RMAP_UNIT 7   // map 0's region map (mesh_set_regions); maps 1..3's: kRmapUnit
#define RTAB_UNIT 8   // the region transforms (mesh_set_recolor): RGBA32F, 2 texels per region
static const int kRmapUnit[RM_MAPS] = { RMAP_UNIT, 9, 10, 11 };   // each map's region map
#define RTAB_W 512    // texels a row: 256 regions
#define BONE_ROW 512  // palette slots per texture row (3 texels each): 1536 x RM_MAX_BONES / 512 fits GLES 3.0's 2048
#define BONE_CLASSES 6   // palette textures of 1, 2, 4 .. 32 rows (RM_MAX_BONES / BONE_ROW): a draw takes the smallest that fits

// The per-draw tables (bone palettes, recolour tables) are textures from pools ("TexPool" below): each texture
// is written once in a frame and not again until MESH_FRAMES_IN_FLIGHT frames later (mesh_frame_end), so an
// upload never writes a texture the GPU may still read. Writing one that pending draws read makes the driver
// wait for the GPU (OpenGL on Metal: glTexSubImage2D -> prepareResourceForCPUAccess -> finishResource), which
// the old ring of 32 did every frame once a frame's draws outnumbered it (Smash 4's fighters: a palette per
// group, each drawn in the opaque and the translucent pass). A pool grows to its frames' demand, up to
// POOL_BYTES; past that it reuses its oldest (correct, may wait). A table identical to one already uploaded
// this frame (the same palette in another pass, the same skeleton drawn again) reuses that texture.
#define MESH_FRAMES_IN_FLIGHT 3
#define POOL_BYTES (32u << 20)
typedef struct TexPool {
    GLuint *tex;     // oldest first from `next` (a ring that grows by inserting at next)
    u32 *epoch;      // the frame each was last written in
    u32 n, cap, next, max;
    GLsizei w, h;
} TexPool;
// The frame's uploaded tables by content: kind (0 palette, 1 recolour), size, hash -> the texture holding it.
#define TCACHE_SLOTS 2048
#define TCACHE_MAX 1536                 // entries a frame (then uploads go uncached)
#define TCACHE_ARENA (2u << 20)         // floats of the entries' copies a frame (8 MB)
typedef struct TCacheEntry { u64 hash; u32 nf, off; GLuint tex; u8 kind, used; } TCacheEntry;

// A program: the shared one (every material's selectors uniforms) or one specialised to a material (prog_for).
#define MESH_ULOCS(X)                                                                                                        \
    X(vp) X(view) X(bones) X(light_dir) X(light_col) X(ambient) X(flags) X(cc0c) X(cc0a) X(cc1c) X(cc1a) X(prim) X(env)    \
    X(primlod) X(alpha_ref) X(tint) X(has_tex) X(chan) X(amb) X(shin) X(texgen) X(tms) X(tmt) X(nst) X(sc) X(sa) X(so)       \
    X(sk) X(nl) X(lpos) X(ldir) X(lcol) X(la) X(lk) X(sdir) X(scol) X(fog) X(fogp) X(fogc) X(tproj) X(ntex) X(ptex) X(pmap) \
    X(pbr) X(rim) X(sss) X(sss2) X(rc) X(rtab) X(rvc) X(cap) X(capo) X(freg) X(wd0) X(wd1) X(wd2) X(shd) X(amode) X(asky) X(agnd) X(fsky) X(fgnd) X(sh)    \
    X(srim) X(fres) X(glut) X(lut) X(lkg) X(lkh) X(lkw) X(lon) X(lkl) X(lkr) X(lku) X(lkwr) X(s4) X(s4spec) X(csc) X(s4refl) X(s4rg) X(s4cube) \
    X(ovc) X(ova) X(ovm) X(ovd) X(ovi) X(ovh) X(dcol) X(ibl) X(iblr) X(skys) X(skyc) X(ufog) X(s4f) X(bkd) X(bkc) X(shadow) X(shm) X(shp) \
    X(clipy) X(win) X(vbase) X(wanc) X(shx) X(sanc) X(wtr) X(wtrd)
typedef struct MeshProg {
    GLuint id;
#define MESH_ULOC_FIELD(n) GLint u_##n;
    MESH_ULOCS(MESH_ULOC_FIELD)
#undef MESH_ULOC_FIELD
    GLint u_tex[RM_MAPS], u_rmap[RM_MAPS];
    u32 view_gen;   // the mesh_draw call whose view uniforms it holds
} MeshProg;

// What a specialised program fixes: the material's structure (MESH_SPEC_FLAGS of its flags, its maps, the
// stage program's selectors or the N64 combiner's), not its colours, matrices or the view.
typedef struct ProgSlot { ProgKey key; u64 hash; MeshProg *p; bool used, pending; GlcJob *job; } ProgSlot;   // job: linking on glcompile's thread
#define PROG_SLOTS 4096        // the specialised programs' table (open addressing)
#define MESH_COMPILE_NS 2000000ull   // compiling begun in any 16 ms window while a frame draws: one program
#define MESH_TRICKLE_NS 250000000ull   // deferred: one drawn material's program a quarter second (prog_for)

static struct {
    GLuint white, vs;
    MeshProg uber, *cur;
    u32 view_gen;
    const MeshView *view;   // the current mesh_draw's view (its uniforms go to each program it binds)
    // The specialised programs (prog_build): a draw takes the shared program until its own is built.
    ProgSlot *slot;
    u32 nprogs, nfail, npending;
    u64 window_ns, spent_ns, compile_ns_total;
    int spec;   // -1 unknown; 0 with $SM_MESH_UBER: the shared program everywhere (comparisons)
    bool defer; // mesh_programs_defer: draws build at most one program each MESH_TRICKLE_NS (the rest wait for the next pump)
    u64 trickle_ns;   // the last such build
    u32 *fly;         // slots whose program links on glcompile's thread (glc_submit), polled by mesh_programs_pump / pending
    u32 nfly, cfly;
    u32 nhit;         // programs whose binary came from the import cache
    // The bone palettes (TexPool above), a pool per size class
    TexPool bones_pool[BONE_CLASSES];
    GLuint bones_tex;         // the palette the last mesh_draw uploaded (mesh_draw with bones NULL reuses it)
    GLuint bones_none;        // bound before any upload (zeros)
    // the recolour: the transform tables, a pool like the palettes', the next mesh_draw's table
    TexPool rtab_pool;
    u32 epoch;                // frames ended (mesh_frame_end)
    TCacheEntry *tcache;      // TCACHE_SLOTS, this frame's uploads
    u32 tcache_n, arena_used;
    f32 *arena;               // their contents (TCACHE_ARENA floats)
    GLuint img_prog, img_vao, img_vbo;
    GLint ui_tex, ui_tint;
    f32 bones[RM_MAX_BONES * 12];
    MeshOverlay ovl;          // the current mesh_draw's
} s_m;

static const char *kGLSL =
    // the recolour's transform (mesh_set_recolor): region r's row of u_rtab applied to a colour in OKLab; both stages
    // (the fragment stage's texels, the vertex stage's vertex colours)
    "uniform highp sampler2D u_rtab;\n"
    "vec3 rc_lin(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }\n"
    "vec3 rc_srgb(vec3 c) { c = max(c, vec3(0.0)); return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }\n"
    "vec3 rc_xf(vec3 c, int r) {\n"
    "    vec4 m = texelFetch(u_rtab, ivec2(r * 2, 0), 0), o = texelFetch(u_rtab, ivec2(r * 2 + 1, 0), 0);\n"
    "    if (m == vec4(1.0, 0.0, 0.0, 1.0) && o == vec4(0.0, 0.0, 1.0, 0.0)) return c;\n"
    "    vec3 l = rc_lin(c);\n"
    "    vec3 lms = vec3(dot(l, vec3(0.4122214708, 0.5363325363, 0.0514459929)), dot(l, vec3(0.2119034982, 0.6806995451, 0.1073969566)),\n"
    "                    dot(l, vec3(0.0883024619, 0.2817188376, 0.6299787005)));\n"
    "    lms = pow(max(lms, vec3(0.0)), vec3(1.0 / 3.0));\n"
    "    vec3 lab = vec3(dot(lms, vec3(0.2104542553, 0.7936177850, -0.0040720468)), dot(lms, vec3(1.9779984951, -2.4285922050, 0.4505937099)),\n"
    "                    dot(lms, vec3(0.0259040371, 0.7827717662, -0.8086757660)));\n"
    "    vec2 ab = vec2(dot(m.xy, lab.yz), dot(m.zw, lab.yz)) + o.xy;\n"
    "    float L = lab.x * o.z + o.w;\n"
    "    vec3 k = vec3(L + 0.3963377774 * ab.x + 0.2158037573 * ab.y, L - 0.1055613458 * ab.x - 0.0638541728 * ab.y,\n"
    "                  L - 0.0894841775 * ab.x - 1.2914855480 * ab.y);\n"
    "    k = k * k * k;\n"
    "    vec3 lin = vec3(dot(k, vec3(4.0767416621, -3.3077115913, 0.2309699292)), dot(k, vec3(-1.2684380046, 2.6097574011, -0.3413193665)),\n"
    "                    dot(k, vec3(-0.0041960863, -0.7034186147, 1.7076127010)));\n"
    "    return clamp(rc_srgb(lin), 0.0, 1.0);\n"
    "}\n"
    "#ifdef VERTEX\n"
    "layout(location = 0) in vec3 a_pos;\n"
    "layout(location = 1) in vec2 a_uv0;\n"
    "layout(location = 2) in vec2 a_uv1;\n"
    "layout(location = 3) in vec4 a_col;\n"
    // (SDL_GPU: the bone index and the normal come as integer formats (USHORT2, BYTE4, mesh_gpu.c), which Vulkan and D3D12 only
    // feed to integer inputs; GL's glVertexAttribPointer converts them to float itself, as Metal did)
    "#ifdef SM_GPU_BACKEND\n"
    "layout(location = 4) in uvec2 a_bone_u;\n"
    "layout(location = 5) in ivec4 a_nrm_i;\n"
    "#define a_bone float(a_bone_u.x)\n"
    "#define a_nrm vec4(a_nrm_i)\n"
    "#else\n"
    "layout(location = 4) in float a_bone;\n"
    "layout(location = 5) in vec4 a_nrm;\n"
    "#endif\n"
    "layout(location = 6) in vec4 a_uv23;\n"   // UV sets 2 and 3 (RM_TG_UV2, RM_TG_UV3)
    "uniform mat4 u_vp;\n"
    "#ifdef SM_GPU_BACKEND\n"
    "uniform float u_ypol;\n"
    "#endif\n"
    "uniform mat4 u_view;\n"
    "uniform highp sampler2D u_bones;\n"
    "uniform vec3 u_light_dir, u_light_col, u_ambient;\n"
    "#ifndef SPEC\n"
    "uniform int u_flags, u_chan;\n"
    "uniform ivec4 u_texgen;\n"
    "#endif\n"
    "uniform vec4 u_amb, u_dcol;\n"
    "uniform int u_ninst;\n"     // mesh_draw_instanced: this draw's copies (0: one, as it is)
    "uniform vec4 u_inst[120];\n" // each copy's 3x4 transform, a row to a vec4 (MESH_INST_MAX x 3)
    "uniform float u_shin;\n"
    "uniform vec4 u_tms[4], u_tmt[4];\n"
    "uniform int u_nl;\n"
    "uniform vec4 u_lpos[8], u_lcol[8];\n"
    "uniform vec3 u_ldir[8], u_la[8], u_lk[8];\n"
    "uniform vec3 u_sdir, u_scol;\n"
    "uniform mat4 u_tproj;\n"
    "uniform int u_rvc;\n"       // the recolour: the region a flat draw's vertex colours take (mesh_set_draw_regions), 0 none
    "uniform vec4 u_shd[12];\n"   // mesh_set_shed (MESH_SHED_N vec4s)
    "uniform vec4 u_win[4];\n"   // mesh_set_wire_in (MESH_WIN_N vec4s)
    "uniform int u_vbase;\n"     // its anchor base: a triangle's number is gl_VertexID / 3 + u_vbase (it may be below 0: a call's range starts at its first drawn
                                  // triangle); -2^30 or below none (mesh_gpu.c WIN_NONE)
    "uniform highp sampler2D u_wanc;\n"   // its anchors (MESH_CAPTURE_ANCHOR's target)
    "uniform vec4 u_shx[32];\n"   // mesh_set_shed_bones (MESH_SHED_SEGS joints)
    "uniform highp sampler2D u_sanc;\n"   // mesh_set_shed_anchors
    "float shd_h(float x) { return fract(sin(x * 12.9898 + 78.233) * 43758.5453); }\n"
    "vec3 rot_ax(vec3 l, vec3 ax, float ang) { float ca = cos(ang), sa = sin(ang); return l * ca + cross(ax, l) * sa + ax * dot(ax, l) * (1.0 - ca); }\n"
    "uniform int u_cap;\n"       // mesh_set_capture: 1 the albedo (the lights taken out), 2..5 data layers
    "uniform float u_lkwr;\n"    // mesh_set_look: + the diffuse wrap (0: the game's N.L)
    "float lk_nl(float d) { return u_lkwr != 0.0 ? max((d + u_lkwr) / (1.0 + u_lkwr), 0.0) : max(d, 0.0); }\n"
    "out vec3 v_eye;\n"
    "out vec3 v_opos;\n"       // the vertex's place before the bones (the model's space): the ink's blobs (mesh_set_overlay ink)
    "out vec4 v_pq;\n"
    "out vec2 v_uv0;\n"
    "out vec2 v_uv1;\n"
    "out vec4 v_shade;\n"
    "out vec4 v_ras1;\n"
    "out vec4 v_tc01;\n"
    "out vec4 v_tc23;\n"
    "out vec3 v_en;\n"          // RM_PIXEL: the eye-space normal
    "out vec4 v_vcol;\n"        // RM_PIXEL: the vertex colour
    "out vec4 v_wt;\n"          // RM_WATER: the raw weight bytes (RmVertex.nrm)
    "flat out float v_slot;\n"  // the palette slot (mesh_set_capture SLOT: the bone layer)
    "out vec3 v_bary;\n"
    "out float v_shl;\n"       // the shed's longest piece in pixels (mesh_set_shed [4].z; 0: no limit)
    "out float v_win;\n"       // mesh_set_wire_in: the piece's strength (1: in place)
    "flat out vec4 v_anc;\n"   // MESH_CAPTURE_ANCHOR: the triangle's anchor (a corner's world position, its number + 1)
       // the triangle corner (the WIRE captures; the draws are plain triangle lists, first a multiple of 3)\n"
    "vec2 texgen(int g, int i, vec3 en) {\n"
    "    vec2 b = g == 1 ? a_uv1 : g == 2 ? vec2(en.x * 0.5 + 0.5, -en.y * 0.5 + 0.5) : g == 4 ? a_uv23.xy : g == 5 ? a_uv23.zw : a_uv0;\n"
    "    vec3 h = vec3(b, 1.0);\n"
    "    return vec2(dot(u_tms[i].xyz, h), dot(u_tmt[i].xyz, h));\n"
    "}\n"
    "void main() {\n"
    "    int b = int(a_bone + 0.5);\n"
    "    ivec2 bt = ivec2((b % 512) * 3, b / 512);\n"   // BONE_ROW slots a row
    "    vec4 r0 = texelFetch(u_bones, bt, 0);\n"
    "    vec4 r1 = texelFetch(u_bones, bt + ivec2(1, 0), 0);\n"
    "    vec4 r2 = texelFetch(u_bones, bt + ivec2(2, 0), 0);\n"
    "    if (u_ninst > 0) {\n"   // the copy's transform after the bones (the normals take the rotation and scale, the lights stay the world's)
    "#ifdef SM_GPU_BACKEND\n"
    "        int ii = gl_InstanceIndex;\n"
    "#else\n"
    "        int ii = gl_InstanceID;\n"
    "#endif\n"
    "        vec4 m0 = u_inst[3 * ii], m1 = u_inst[3 * ii + 1], m2 = u_inst[3 * ii + 2];\n"
    "        vec4 a0 = r0, a1 = r1, a2 = r2;\n"
    "        r0 = vec4(m0.x * a0.xyz + m0.y * a1.xyz + m0.z * a2.xyz, dot(m0.xyz, vec3(a0.w, a1.w, a2.w)) + m0.w);\n"
    "        r1 = vec4(m1.x * a0.xyz + m1.y * a1.xyz + m1.z * a2.xyz, dot(m1.xyz, vec3(a0.w, a1.w, a2.w)) + m1.w);\n"
    "        r2 = vec4(m2.x * a0.xyz + m2.y * a1.xyz + m2.z * a2.xyz, dot(m2.xyz, vec3(a0.w, a1.w, a2.w)) + m2.w);\n"
    "    }\n"
    "    vec4 p = vec4(a_pos, 1.0);\n"
    "    vec3 w = vec3(dot(r0, p), dot(r1, p), dot(r2, p));\n"
    // the line space (mesh_set_wire_trace): the posed place before the shed and the wire-in move it; each rigid motion below is kept so the
    // eye can be taken back into it (a piece's traced lines stay on it)
    "    vec3 wl = w;\n"
    "    bool iv_s = false, iv_w = false;\n"
    "    vec3 is_P = vec3(0.0), is_A = vec3(0.0), is_ax = vec3(0.0, 0.0, 1.0), iw_P = vec3(0.0), iw_o = vec3(0.0), iw_ax = vec3(0.0, 0.0, 1.0);\n"
    "    float is_sc = 1.0, is_ang = 0.0, iw_sc = 1.0, iw_ang = 0.0;\n"
    // the shed (mesh_set_shed): of the triangles inside the sphere round the victim, a hashed share is carried off whole (one rigid motion for the three corners:
    // turned about a hashed axis through the sphere's middle, scaled down, set at a place on the burst round the hit point or on the trail to the victim);
    // every other triangle collapses to the sphere's middle (no area)
    "    if (u_shd[0].w > 0.0 && u_shd[4].w < 0.5) {\n"
    "        vec3 V = u_shd[1].xyz;\n"
    "        float tri = float(gl_VertexID / 3) * 1.0 + u_shd[2].y;\n"
    "        float h0 = shd_h(tri);\n"
    "        bool isb = h0 < u_shd[3].x, ist = !isb && h0 < u_shd[3].x + u_shd[3].y;\n"
    "        if (length(w - V) > u_shd[1].w * 1.0 || !(isb || ist)) w = V;\n"
    "        else {\n"
    "            vec3 ht = vec3(shd_h(tri + 1.7), shd_h(tri + 3.9), shd_h(tri + 6.3)) * 2.0 - 1.0;\n"
    "            vec3 hr = vec3(shd_h(tri + 8.1), shd_h(tri + 9.7), shd_h(tri + 11.3)) * 2.0 - 1.0;\n"
    "            float hb = shd_h(tri + 13.1), hc = shd_h(tri + 14.9), hd = shd_h(tri + 16.7);\n"
    "            float u = u_shd[2].x, ts = u_shd[2].z;\n"
    "            vec3 P;\n"
    "            float sc = mix(u_shd[4].x, u_shd[4].y, hc);\n"
    "            if (isb) {\n"
    "                float rr = u_shd[0].w * (0.25 + 0.75 * hb);\n"
    "                P = u_shd[0].xyz + normalize(ht + vec3(1e-4)) * rr * u;\n"
    "                sc *= mix(1.0, 0.55, hb);\n"
    "            } else {\n"
    "                float s = hb;\n"
    "                float f = s * (u_shd[3].z - 1.0);\n"
    "                int i0 = min(int(f), int(u_shd[3].z) - 2);\n"
    "                P = mix(u_shd[5 + i0].xyz, u_shd[6 + i0].xyz, f - float(i0));\n"
    "                P += ht * u_shd[3].w * (1.0 - 0.6 * s) * (0.5 + 0.5 * u);\n"
    "                sc *= mix(0.55, 1.0, s);\n"
    "            }\n"
    "            float ang = 6.2832 * hd + u_shd[2].w * (hc - 0.5) * ts;\n"
    "            vec3 ax = normalize(hr + vec3(1e-4));\n"
    "            vec3 l = w - V;\n"
    "            float ca = cos(ang), sa = sin(ang);\n"
    "            w = P + sc * (l * ca + cross(ax, l) * sa + ax * dot(ax, l) * (1.0 - ca));\n"
    "            iv_s = true, is_P = P, is_A = V, is_ax = ax, is_sc = sc, is_ang = ang;\n"
    "        }\n"
    "    }\n"
    // the shed's LIMB mode (mesh_set_shed [4].w 1 the pieces, 2 the body): the triangle's anchors along the path (mesh_set_shed_anchors, a
    // range per sample, at its number in the wire-in range less a base), its label by the nearest bone segment at the first sample (an
    // extremity's or the core's), a hashed share of the extremities' triangles taken; a piece leaves at a hashed point on the path and lies
    // still where its velocity took it, at a fixed turn about its anchor, expanding slowly from the impact on the clock (mesh.h); the body
    // collapses those triangles (holes)
    "    if (u_shd[0].w > 0.0 && u_shd[4].w > 0.5 && u_ninst == 0) {\n"
    "        int sw = gl_VertexID / 3 + u_vbase - int(u_shd[3].w + 0.5);\n"
    "        vec4 A0 = vec4(0.0);\n"
    "        bool ok = u_vbase > -1073741824 && sw >= 0;\n"
    "        if (ok) { A0 = texelFetch(u_sanc, ivec2(sw % 2048, sw / 2048), 0); ok = abs(A0.w - float(sw + 1)) < 0.5; }\n"   // (MESH_WIN_ANC_W)
    "        bool ext = false;\n"
    "        if (ok) {\n"
    "            float bd = 1e30;\n"
    "            int ns = int(u_shd[3].y + 0.5);\n"
    "            for (int i = 0; i < 32; i++) {\n"   // (MESH_SHED_SEGS)
    "                if (i >= ns) break;\n"
    "                int pc = int(mod(u_shx[i].w, 64.0) + 0.5);\n"
    "                if (pc >= 63) continue;\n"
    "                vec3 a = u_shx[i].xyz, e = u_shx[pc].xyz - a;\n"
    "                float t = clamp(dot(A0.xyz - a, e) / max(dot(e, e), 1e-9), 0.0, 1.0);\n"
    "                float d = length(A0.xyz - a - e * t);\n"
    "                if (d < bd) { bd = d; ext = u_shx[i].w >= 63.5; }\n"
    "            }\n"
    "        }\n"
    "        float tri = float(gl_VertexID / 3) + u_shd[3].x;\n"
    "        bool sel = ext && shd_h(tri) < u_shd[1].x;\n"
    "        if (u_shd[4].w > 1.5) {\n"
    "            if (sel) w = A0.xyz;\n"   // (a hole: no area)
    "        } else if (!sel) w = vec3(0.0);\n"
    "        else {\n"
    "            int nsm = clamp(int(u_shd[0].x + 0.5), 1, 8), st = int(u_shd[1].y + 0.5);\n"
    "            float fp = shd_h(tri + 3.3) * float(max(nsm - 1, 0));\n"   // (where on the path it leaves: between samples j and j + 1)
    "            int j = min(int(fp), max(nsm - 2, 0));\n"
    "            float fr = clamp(fp - float(j), 0.0, 1.0);\n"
    "            vec3 L = A0.xyz, v = u_shd[2].xyz;\n"
    "            if (nsm >= 2) {\n"
    "                int s0 = sw + j * st, s1 = s0 + st;\n"
    "                vec4 B0 = texelFetch(u_sanc, ivec2(s0 % 2048, s0 / 2048), 0), B1 = texelFetch(u_sanc, ivec2(s1 % 2048, s1 / 2048), 0);\n"
    "                if (abs(B0.w - float(s0 + 1)) < 0.5 && abs(B1.w - float(s1 + 1)) < 0.5) {\n"
    "                    float dt = j < 4 ? u_shd[7][j] : u_shd[8][j - 4];\n"
    "                    L = mix(B0.xyz, B1.xyz, fr);\n"
    "                    v += (B1.xyz - B0.xyz) / max(dt, 1.0) * u_shd[2].w;\n"
    "                }\n"
    "            }\n"
    "            float sp = length(v);\n"
    "            if (u_shd[3].z > 0.0 && sp > u_shd[3].z) { v *= u_shd[3].z / sp; sp = u_shd[3].z; }\n"
    "            vec3 hs = vec3(shd_h(tri + 1.7), shd_h(tri + 3.9), shd_h(tri + 6.3)) * 2.0 - 1.0;\n"
    "            vec3 ro = L - u_shd[6].xyz;\n"
    "            vec3 od = normalize(normalize(ro + vec3(1e-4)) + hs * 0.8 + vec3(1e-4));\n"   // (outward from the impact, hashed about it)
    "            v += od * (sp * u_shd[5].z + u_shd[6].w);\n"   // (a share of the path's speed and the least kick)
    "            vec3 sh = v * (u_shd[5].x * mix(0.3, 1.0, shd_h(tri + 5.1)));\n"
    "            float sl = length(sh);\n"
    "            if (u_shd[5].y > 0.0 && sl > 1e-6) sh *= u_shd[5].y * (1.0 - exp(-sl / u_shd[5].y)) / sl;\n"   // (a soft cap)
    "            vec3 P = L + sh;\n"
    "            P = u_shd[6].xyz + (P - u_shd[6].xyz) * (1.0 + u_shd[5].w * u_shd[1].z);\n"   // (the slow expansion from the impact)
    "            vec3 hr = vec3(shd_h(tri + 8.1), shd_h(tri + 9.7), shd_h(tri + 11.3)) * 2.0 - 1.0;\n"
    "            float hc = shd_h(tri + 14.9);\n"
    "            float ang = u_shd[1].w * mix(0.25, 1.0, shd_h(tri + 18.3)) * (shd_h(tri + 16.7) < 0.5 ? -1.0 : 1.0);\n"
    "            float sc = mix(u_shd[4].x, u_shd[4].y, hc);\n"
    "            vec3 ax = normalize(hr + vec3(1e-4));\n"
    "            vec3 l = w - A0.xyz;\n"
    "            float ca = cos(ang), sa = sin(ang);\n"
    "            w = P + sc * (l * ca + cross(ax, l) * sa + ax * dot(ax, l) * (1.0 - ca));\n"
    "            iv_s = true, is_P = P, is_A = A0.xyz, is_ax = ax, is_sc = sc, is_ang = ang;\n"
    "        }\n"
    "    }\n"
    // the wire-in (mesh_set_wire_in): the triangle's anchor (its texel, written by the anchor pass; the three corners read the same one), its
    // time on the diagonal sweep from the anchor's place on the screen plus a hashed delay, and one rigid motion for the three corners: turned
    // about a hashed axis through the anchor, scaled and offset, easing (cubic, no overshoot) into place; the strength fades in with it
    "    v_win = 1.0;\n"
    "    v_anc = vec4(0.0);\n"
    "    if (u_win[0].w > 0.0 && u_ninst == 0) {\n"
    "        int wt = gl_VertexID / 3 + (u_vbase > -1073741824 ? u_vbase : 0);\n"
    "        if (u_cap == 10) v_anc = u_win[2].w > 0.5 ? vec4(0.0, 0.0, 0.0, float(wt + 1)) : vec4(w, float(wt + 1));\n"   // (the corners pass: v_opos below)
    "        else {\n"
    "            vec3 P = w;\n"   // (no anchor: the corner's own place, not rigid)
    "            if (u_vbase > -1073741824) {\n"
    "                vec4 A = texelFetch(u_wanc, ivec2(wt % 2048, wt / 2048), 0);\n"   // (MESH_WIN_ANC_W)
    "                if (abs(A.w - float(wt + 1)) < 0.5) P = A.xyz;\n"
    "            }\n"
    "            vec4 cp = u_vp * vec4(P, 1.0);\n"
    "            vec2 nd = cp.xy / max(abs(cp.w), 1e-4);\n"
    "            float asp = u_win[1].y;\n"
    "            float s = (nd.x * asp - nd.y + asp + 1.0) / (2.0 * (asp + 1.0));\n"   // (0 the top left corner, 1 the bottom right)
    "            s = clamp((s - u_win[3].x) / max(u_win[3].y - u_win[3].x, 1e-3), 0.0, 1.0);\n"
    "            float tr = float(wt) + u_win[1].z;\n"
    "            float p = clamp((u_win[0].x - s * u_win[0].y - shd_h(tr + 21.7) * u_win[1].x) / max(u_win[0].z, 1e-3), 0.0, 1.0);\n"
    "            if (u_win[3].z > 0.5) p = 1.0 - p;\n"   // (the OUT: the in reversed, on the same top-left-first sweep)
    "            if (p < 1.0) {\n"
    "                float k = (1.0 - p) * (1.0 - p) * (1.0 - p);\n"
    "                vec3 ax = normalize(vec3(shd_h(tr + 23.1), shd_h(tr + 25.3), shd_h(tr + 27.9)) * 2.0 - 1.0 + vec3(1e-4));\n"
    "                vec3 od = normalize(vec3(shd_h(tr + 29.3), shd_h(tr + 31.1), shd_h(tr + 33.7)) * 2.0 - 1.0 + vec3(1e-4));\n"
    "                float ang = u_win[2].x * mix(0.4, 1.0, shd_h(tr + 35.9)) * k;\n"
    "                float sc = mix(1.0, u_win[1].w, k);\n"
    "                vec3 l = w - P;\n"
    "                float ca = cos(ang), sa = sin(ang);\n"
    "                w = P + od * (u_win[2].y * mix(0.3, 1.0, shd_h(tr + 37.3)) * k) + sc * (l * ca + cross(ax, l) * sa + ax * dot(ax, l) * (1.0 - ca));\n"
    "                iv_w = true, iw_P = P, iw_o = od * (u_win[2].y * mix(0.3, 1.0, shd_h(tr + 37.3)) * k), iw_ax = ax, iw_sc = sc, iw_ang = ang;\n"
    "                v_win = smoothstep(0.0, 0.7, p);\n"
    "            }\n"
    "        }\n"
    "    }\n"
    "    gl_Position = u_vp * vec4(w, 1.0);\n"
    // RM_POINT: a GX point's square, the corner in a_uv23.xy and its half side in pixels of the game's 640 x 480 frame in .z
    "    if ((u_flags & 4194304) != 0) gl_Position.xy += a_uv23.xy * a_uv23.z * vec2(2.0 / 640.0, 2.0 / 480.0) * gl_Position.w;\n"
    // the anchor pass: the triangle's texel covered by a small triangle round its centre (the target's rows in u_win[2].z; GL's
    // row order, before the flip)
    "    if (u_cap == 10) {\n"
    "        int wt = gl_VertexID / 3 + u_vbase, wc = gl_VertexID % 3;\n"
    "        vec2 px = vec2(float(wt % 2048), float(wt / 2048)) + 0.5 + (wc == 0 ? vec2(-0.4) : wc == 1 ? vec2(0.8, -0.4) : vec2(-0.4, 0.8));\n"
    "        gl_Position = u_vbase <= -1073741824 || wt < 0 || u_win[0].w <= 0.0 ? vec4(-2.0, -2.0, 0.0, 1.0) : vec4(px / vec2(2048.0, max(u_win[2].z, 1.0)) * 2.0 - 1.0, 0.0, 1.0);\n"
    "    }\n"
    "#ifdef SM_GPU_BACKEND\n"
    "    gl_Position.y *= u_ypol;\n"
    "#endif\n"
    "    v_eye = (u_view * vec4(w, 1.0)).xyz;\n"
    "    v_opos = a_pos;\n"
    // the WIRE layers: v_opos the line space's place and v_anc the eye there (mesh_set_wire_trace: the rigid motions undone, so the eye ray
    // meets the traced lines where the piece was); the anchor pass's corners pass (u_win[2].w = the corner + 1): its corner's place times 3
    // on that corner, 0 on the others, so the texel at the small triangle's middle (a third of each) reads the corner
    "    if (u_cap == 8 || u_cap == 9) {\n"
    "        vec3 E = (-u_view[3].xyz) * mat3(u_view);\n"   // (a rigid view: the eye in the world)
    "        if (iv_w) E = iw_P + rot_ax(E - iw_P - iw_o, iw_ax, -iw_ang) / max(iw_sc, 1e-4);\n"
    "        if (iv_s) E = is_A + rot_ax(E - is_P, is_ax, -is_ang) / max(is_sc, 1e-4);\n"
    "        v_opos = wl, v_anc = vec4(E, 1.0);\n"
    "    } else if (u_cap == 10) v_opos = u_win[2].w > 0.5 && gl_VertexID % 3 == int(u_win[2].w - 0.5) ? 3.0 * wl : vec3(0.0);\n"
    "    vec4 pq = u_tproj * vec4(w, 1.0);\n"
    "    v_pq = pq.xywz;\n"
    "    v_uv0 = a_uv0;\n"
    "    v_uv1 = a_uv1;\n"
    "    v_ras1 = vec4(0.0);\n"
    "    v_tc01 = vec4(0.0);\n"
    "    v_tc23 = vec4(0.0);\n"
    "    v_en = vec3(0.0, 0.0, 1.0);\n"
    "    v_vcol = vec4(1.0);\n"
    "    v_wt = a_nrm;\n"
    "    v_slot = a_bone;\n"
    "    v_bary = vec3(float(gl_VertexID % 3 == 0), float(gl_VertexID % 3 == 1), float(gl_VertexID % 3 == 2));\n"
    "    v_shl = u_shd[0].w > 0.0 ? u_shd[4].z : 0.0;\n"

    "    vec4 vc = u_rvc != 0 ? vec4(rc_xf(a_col.rgb, u_rvc), a_col.a) : a_col;\n"   // the vertex colour, recoloured
    "    if ((u_flags & 16384) != 0) {\n" // RM_STAGED
    "        vec3 n = a_nrm.xyz;\n"
    "        vec3 wn = normalize(vec3(dot(r0.xyz, n), dot(r1.xyz, n), dot(r2.xyz, n)) + vec3(1e-6));\n"
    "        vec3 en = normalize(mat3(u_view) * wn);\n"
    "        v_en = en;\n"
    "        v_vcol = vc;\n"
    "        if ((u_flags & 65536) != 0) {\n"   // RM_PIXEL: lit per pixel
    "            v_shade = vec4(1.0);\n"
    "            v_tc01 = vec4(texgen(u_texgen.x, 0, en), texgen(u_texgen.y, 1, en));\n"
    "            v_tc23 = vec4(texgen(u_texgen.z, 2, en), texgen(u_texgen.w, 3, en));\n"
    "            return;\n"
    "        }\n"
    // Scene lights (u_nl > 0), GX style per vertex: channel 0 sums each diffuse light's colour times
    // N.L clamped times the angle over the distance attenuation (GXInitLightAttn); channel 1 sums each
    // specular light's highlight (u_lcol.w: 1 diffuse, 2 specular). Without them the stand-in light.
    "        vec3 acc = vec3(0.0), spc = vec3(0.0);\n"
    "        bool lit = u_chan >= 2, spec = u_shin > 0.0;\n"
    "        if (u_nl == 0) {\n"
    "            acc = u_light_col * lk_nl(dot(wn, u_light_dir));\n"
    "        }\n"
    "        for (int i = 0; i < 8; i++) {\n"
    "            if (i >= u_nl) break;\n"
    "            int fl = int(u_lcol[i].w + 0.5);\n"
    "            vec3 L = u_lpos[i].xyz;\n"
    "            float att = 1.0;\n"
    "            if (u_lpos[i].w > 0.5) {\n"
    "                vec3 d = u_lpos[i].xyz - w;\n"
    "                float dist = length(d);\n"
    "                L = d / max(dist, 1e-6);\n"
    "                float c = dot(-L, u_ldir[i]);\n"
    "                float num = max(u_la[i].x + u_la[i].y * c + u_la[i].z * c * c, 0.0);\n"
    "                att = num / max(u_lk[i].x + u_lk[i].y * dist + u_lk[i].z * dist * dist, 1e-6);\n"
    "            }\n"
    "            float nl = dot(wn, L);\n"
    "            if (lit && (fl & 1) != 0) acc += u_lcol[i].rgb * lk_nl(nl) * att;\n"
    "            if (spec && (fl & 2) != 0 && nl > 0.0) {\n"
    // the half-angle vector with the view direction (lobj.c:HSD_LObjSetupSpecularInit)
    "                vec3 hv = normalize(normalize(mat3(u_view) * L) + vec3(0.0, 0.0, 1.0));\n"
    "                float c = max(dot(en, hv), 0.0);\n"
    "                spc += u_lcol[i].rgb * c * c / max(u_shin * 0.5 + (1.0 - u_shin * 0.5) * c * c, 1e-4);\n"
    "            }\n"
    "        }\n"
    "        if (lit) {\n"
    "            v_shade = vec4(clamp(u_amb.rgb * u_ambient + acc, 0.0, 1.0), 1.0);\n"
    "            if (u_chan == 3) v_shade *= vc;\n" // RM_CHAN_LIT_VTX
    "        } else if (u_chan == 1) {\n"
    "            v_shade = vc;\n"
    "        } else {\n"
    "            v_shade = vec4(1.0);\n"
    "        }\n"
    "        if (spec && u_nl == 0) {\n"
    "            vec3 le = normalize(mat3(u_view) * u_sdir);\n"
    "            vec3 hv = normalize(le + vec3(0.0, 0.0, 1.0));\n"
    "            float c = max(dot(en, hv), 0.0), s;\n"
    // RM_GX_SPEC: GX's specular attenuation (GXInitLightShininess: a = (0, 0, 1), k = (s/2, 0,
    // 1 - s/2) over cos(N, H)), a broader highlight than the Phong power
    "            if ((u_flags & 32768) != 0) s = c * c / max(u_shin * 0.5 + (1.0 - u_shin * 0.5) * c * c, 1e-4);\n"
    "            else s = pow(c, u_shin);\n"
    "            if (dot(en, le) <= 0.0) s = 0.0;\n"
    "            spc = u_scol * s;\n"
    "        }\n"
    "        if (spec) v_ras1 = vec4(clamp(spc, 0.0, 1.0), 1.0);\n"
    // the albedo: the channel at an average light (N.L = 0.5), clamped as the game clamps it, so a material adding a
    // constant after the light (Brawl's Kirby: its pink) keeps it instead of saturating to white under a full light.
    // The bake scales it back up (BakePortrait.gain: a white material's channel there); no highlight
    "        if (u_cap == 1) {\n"
    "            if (lit) v_shade = vec4(clamp(u_amb.rgb * u_ambient + 0.5 * u_light_col, 0.0, 1.0), 1.0) * (u_chan == 3 ? vc : vec4(1.0));\n"
    "            v_ras1 = vec4(0.0, 0.0, 0.0, v_ras1.a);\n"
    "        }\n"
    "        v_tc01 = vec4(texgen(u_texgen.x, 0, en), texgen(u_texgen.y, 1, en));\n"
    "        v_tc23 = vec4(texgen(u_texgen.z, 2, en), texgen(u_texgen.w, 3, en));\n"
    "        return;\n"
    "    }\n"
    "    if ((u_flags & 1) != 0) {\n" // RM_LIT: the colour bytes are a signed normal
    "        vec3 n = a_col.xyz * 255.0;\n"
    "        n = mix(n, n - 256.0, step(127.5, n)) / 127.0;\n"
    "        vec3 wn = normalize(vec3(dot(r0.xyz, n), dot(r1.xyz, n), dot(r2.xyz, n)) + vec3(1e-6));\n"
    "        vec3 dc = u_dcol.a > 0.0 ? u_dcol.rgb : vec3(1.0), ac = u_dcol.a > 0.0 ? u_amb.rgb : vec3(1.0);\n"
    "        v_shade = vec4(clamp(u_dcol.a > 0.0 ? ac + dc * lk_nl(dot(wn, u_light_dir)) : u_ambient + u_light_col * lk_nl(dot(wn, u_light_dir)), 0.0, 1.0), a_col.a);\n"
    "        v_en = normalize(mat3(u_view) * wn);\n"   // (the normal layer: mesh_set_capture)
    // the albedo: white, but for the light colours a material sets (N64 lit draws: Yoshi's red feet, Link's green, DK's brown):
    // the same average light as the game's shade, over a white material's, so a white material stays 1
    "        if (u_cap == 1) v_shade = vec4(clamp((u_dcol.a > 0.0 ? ac + dc * 0.5 : u_ambient + 0.5 * u_light_col) / max(u_ambient + 0.5 * u_light_col, vec3(1e-4)), 0.0, 1.0), a_col.a);\n"
    "        if ((u_flags & 512) != 0) {\n" // RM_TEXGEN: spherical environment map from the eye-space normal
    "            vec3 en = normalize(mat3(u_view) * wn);\n"
    "            v_uv0 = en.xy * vec2(0.5, -0.5) + 0.5;\n"
    "            v_uv1 = v_uv0;\n"
    "        }\n"
    "    } else {\n"
    "        v_shade = vc;\n"
    "    }\n"
    "    if ((u_flags & 2048) == 0) v_shade = vec4(1.0);\n" // no RM_SHADE: flat white
    "}\n"
    "#endif\n"
    "#ifdef FRAGMENT\n"
    "in vec3 v_eye;\n"
    "in vec3 v_opos;\n"
    "in vec4 v_pq;\n"
    "#ifdef SM_GPU_BACKEND\n"
    "uniform float u_dfdy;\n"
    "#define SM_DFDY(x) (dFdy(x) * u_dfdy)\n"
    "#else\n"
    "#define SM_DFDY(x) dFdy(x)\n"
    "#endif\n"
    "#ifndef SPEC\n"
    "uniform ivec4 u_texgen;\n"
    "uniform ivec2 u_pmap;\n"          // normal map's slot (-1 none), PRM's slot (-1 none)
    "uniform int u_rc;\n"              // bit per map whose texture has a region map (its colour layers)
    "uniform int u_chan;\n"
    "uniform int u_flags, u_has_tex, u_nst;\n"
    "uniform ivec4 u_cc0c, u_cc0a, u_cc1c, u_cc1a;\n"
    "uniform ivec4 u_sc[12], u_sa[12], u_so[12];\n"
    "#endif\n"
    "in vec2 v_uv0;\n"
    "in vec2 v_uv1;\n"
    "in vec4 v_shade;\n"
    "in vec4 v_ras1;\n"
    "in vec4 v_tc01;\n"
    "in vec4 v_tc23;\n"
    "in vec3 v_en;\n"
    "in vec4 v_vcol;\n"
    "in vec4 v_wt;\n"
    "flat in float v_slot;\n"
    "in vec3 v_bary;\n"
    "in float v_shl;\n"
    "in float v_win;\n"
    "flat in vec4 v_anc;\n"

    "uniform sampler2D u_tex0, u_tex1, u_tex2, u_tex3;\n"
    // RM_PIXEL: the normal and PRM maps, the map slots whose coordinates they read, the material's
    // roughness/metalness/specular and rim; the view's lights (the vertex stage's uniforms)
    "uniform sampler2D u_ntex, u_ptex;\n"
    "uniform vec4 u_pbr, u_rim, u_sss, u_sss2;\n"
    // the recolour (mesh_set_regions / mesh_set_recolor): map 0's albedo per region, in OKLab
    "uniform highp sampler2D u_rmap0, u_rmap1, u_rmap2, u_rmap3;\n"
    "vec3 g_alb;\n"
    // mesh_set_capture: the mode, whether the draw is opaque (its alpha is coverage 1), a flat draw's region; the
    // region the pixel shows (map 0's, a colour layer's over it where that layer is opaque, a flat draw's)
    "uniform int u_cap, u_capo, u_freg;\n"
    "uniform vec4 u_wd0, u_wd1, u_wd2;\n"   // the WIRE layers' depth falloff and layer weights (mesh_set_capture_wire)
    "uniform vec4 u_wtr[4];\n"   // mesh_set_wire_trace (MESH_WTR_N vec4s; [0].w 0: off)
    "uniform highp sampler2D u_wtrd;\n"   // its lines and their grid
    "int g_rid = 0, g_lr = 0;\n"
    "vec3 recolor(vec3 c, int k, vec2 uv) {\n"
    "    float v = k == 0 ? texture(u_rmap0, uv).r : k == 1 ? texture(u_rmap1, uv).r : k == 2 ? texture(u_rmap2, uv).r : texture(u_rmap3, uv).r;\n"
    "    int r = int(v * 255.0 + 0.5);\n"
    "    g_lr = r;\n"
    "    return r == 0 ? c : rc_xf(c, r);\n"
    "}\n"
    "uniform mat4 u_view;\n"
    "uniform vec2 u_clipy;\n"   // MeshView.clip_below: on, the world height under which nothing is drawn
    "uniform vec3 u_light_dir, u_light_col, u_ambient;\n"
    "uniform vec4 u_amb;\n"
    "uniform int u_nl;\n"
    "uniform vec4 u_lpos[8], u_lcol[8];\n"
    "uniform vec3 u_ldir[8], u_la[8], u_lk[8];\n"
    "vec4 g_ras0;\n"                   // channel 0 as the stage program reads it
    "vec4 g_ras1;\n"                   // channel 1 (the highlight capture runs the program again without it)
    "vec3 g_hl = vec3(0.0);\n"         // the highlight layer of a stage program: what channel 1 added to its colour

    "uniform vec4 u_prim, u_env, u_tint;\n"
    "uniform float u_primlod, u_alpha_ref;\n"
    "uniform vec4 u_sk[12];\n"
    "uniform ivec2 u_fog;\n"          // GX fog type (0 none), range adjusted
    "uniform vec2 u_fogp;\n"          // start, end
    "uniform vec3 u_fogc;\n"
    "uniform vec4 u_ovc, u_ova, u_ovm;\n"   // mesh_set_overlay: the colour (rgb, amount), the light's added term (w: on)
    "uniform vec3 u_ovd;\n"                 // and multiplied term, its eye-space direction toward it
    "uniform vec4 u_ovi;\n"                 // the ink: colour, the share of the body it covers (0: none)
    "uniform vec4 u_ovh;\n"                 // the hue rotation: angle (radians), amount (0: none)
    "float ink_h(vec3 p) { return fract(sin(dot(p, vec3(127.1, 311.7, 74.7))) * 43758.5453); }\n"
    "float ink_n(vec3 p) {\n"   // value noise, smoothed
    "    vec3 i = floor(p), f = fract(p);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    return mix(mix(mix(ink_h(i), ink_h(i + vec3(1, 0, 0)), f.x), mix(ink_h(i + vec3(0, 1, 0)), ink_h(i + vec3(1, 1, 0)), f.x), f.y),\n"
    "               mix(mix(ink_h(i + vec3(0, 0, 1)), ink_h(i + vec3(1, 0, 1)), f.x), mix(ink_h(i + vec3(0, 1, 1)), ink_h(i + vec3(1, 1, 1)), f.x), f.y), f.z);\n"
    "}\n"
    "out vec4 o_col;\n"
    "vec4 R[12];\n"
    "vec3 selc(int i, vec4 cb, vec4 t0, vec4 t1, vec4 sh) {\n"
    "    if (i == 0) return cb.rgb; if (i == 1) return t0.rgb; if (i == 2) return t1.rgb;\n"
    "    if (i == 3) return u_prim.rgb; if (i == 4) return sh.rgb; if (i == 5) return u_env.rgb;\n"
    "    if (i == 6) return vec3(1.0); if (i == 8) return vec3(cb.a); if (i == 9) return vec3(t0.a);\n"
    "    if (i == 10) return vec3(t1.a); if (i == 11) return vec3(u_prim.a); if (i == 12) return vec3(sh.a);\n"
    "    if (i == 13) return vec3(u_env.a); if (i == 15) return vec3(u_primlod); if (i == 16) return vec3(0.5);\n"
    "    return vec3(0.0);\n"
    "}\n"
    "float sela(int i, vec4 cb, vec4 t0, vec4 t1, vec4 sh) {\n"
    "    if (i == 0) return cb.a; if (i == 1) return t0.a; if (i == 2) return t1.a; if (i == 3) return u_prim.a;\n"
    "    if (i == 4) return sh.a; if (i == 5) return u_env.a; if (i == 6) return 1.0; if (i == 15) return u_primlod;\n"
    "    return 0.0;\n"
    "}\n"
    "vec4 cycle(ivec4 c, ivec4 a, vec4 cb, vec4 t0, vec4 t1, vec4 sh) {\n"
    "    vec3 rgb = (selc(c.x, cb, t0, t1, sh) - selc(c.y, cb, t0, t1, sh)) * selc(c.z, cb, t0, t1, sh) + selc(c.w, cb, t0, t1, sh);\n"
    "    float al = (sela(a.x, cb, t0, t1, sh) - sela(a.y, cb, t0, t1, sh)) * sela(a.z, cb, t0, t1, sh) + sela(a.w, cb, t0, t1, sh);\n"
    "    return clamp(vec4(rgb, al), 0.0, 1.0);\n"
    "}\n"
    // a texture's channels through a TEV swap table (rmodel.h RM_SWAP)
    "vec4 tev_swap(vec4 t, int w) {\n"
    "    w ^= 228;\n"
    "    return vec4(t[w & 3], t[(w >> 2) & 3], t[(w >> 4) & 3], t[(w >> 6) & 3]);\n"
    "}\n"
    // stage program inputs (rmodel.h RM_IN_*). Every index is clamped to its array: a specialised program makes i a
    // constant, and NVIDIA's compiler folds it into the branches not taken too and rejects R[-13] there ("error C1068:
    // array index out of bounds", a link failure). Folded, the clamp costs nothing; in the shared program, a min and a max.
    // tools/dev/glsl_index_check.py finds such indexes in $SM_MESH_DUMP's sources.
    "vec3 sin_c(int i, vec4 tx, vec4 k) {\n"
    "    if (i >= 28 && i <= 30) return vec3(g_ras0[clamp(i - 28, 0, 2)]);\n"
    "    if (i >= 32) return vec3(R[clamp(i - 32, 0, 11)].a);\n"
    "    if (i >= 16) return R[clamp(i - 16, 0, 11)].rgb;\n"
    "    if (i == 1) return vec3(1.0); if (i == 2) return vec3(0.5);\n"
    "    if (i == 3) return tx.rgb; if (i == 4) return vec3(tx.a);\n"
    "    if (i == 5) return g_ras0.rgb; if (i == 6) return vec3(g_ras0.a);\n"
    "    if (i == 7) return g_ras1.rgb; if (i == 8) return vec3(g_ras1.a);\n"
    "    if (i == 9) return k.rgb; if (i == 10) return vec3(k.a);\n"
    "    if (i == 11) return vec3(k.r); if (i == 12) return vec3(k.g); if (i == 13) return vec3(k.b);\n"
    "    if (i == 14) return vec3(v_wt.x * (2.0 / 127.0)); if (i == 15) return vec3(v_wt.w * (2.0 / 127.0));\n"
    "    return vec3(0.0);\n"
    "}\n"
    "float sin_a(int i, vec4 tx, vec4 k) {\n"
    "    if (i >= 28 && i <= 30) return g_ras0[clamp(i - 28, 0, 2)];\n"
    "    if (i >= 32) return R[clamp(i - 32, 0, 11)].a;\n"
    "    if (i >= 16) return R[clamp(i - 16, 0, 11)].a;\n"
    "    if (i == 1) return 1.0; if (i == 2) return 0.5;\n"
    "    if (i == 3 || i == 4) return tx.a; if (i == 5 || i == 6) return g_ras0.a;\n"
    "    if (i == 7 || i == 8) return g_ras1.a; if (i == 9 || i == 10) return k.a;\n"
    "    if (i == 11) return k.r; if (i == 12) return k.g; if (i == 13) return k.b;\n"
    "    if (i == 14) return v_wt.x * (2.0 / 127.0); if (i == 15) return v_wt.w * (2.0 / 127.0);\n"
    "    return 0.0;\n"
    "}\n"
    // RM_OP_ADD_LIN: d + mix(a, b, c) in linear light (the colours decoded, the weight as it is), encoded again
    "vec3 stage_add_lin(vec3 a, vec3 b, vec3 c, vec3 d) {\n"
    "    vec3 g = vec3(2.2);\n"
    "    return pow(pow(max(d, vec3(0.0)), g) + mix(pow(max(a, vec3(0.0)), g), pow(max(b, vec3(0.0)), g), c), 1.0 / g);\n"
    "}\n"
    "float tev_bias(int op) {\n"
    "    int b = (op >> 2) & 3; return b == 1 ? 0.5 : b == 2 ? -0.5 : 0.0;\n"
    "}\n"
    "float tev_scale(int op) {\n"
    "    int s = (op >> 4) & 3; return s == 1 ? 2.0 : s == 2 ? 4.0 : s == 3 ? 0.5 : 1.0;\n"
    "}\n"
    // RM_PIXEL lighting (rmodel.h RmDraw.nrm_tex): per-pixel diffuse over the normal-mapped normal, a
    // GGX specular and an environment term, in eye space
    "vec2 slot_tc(int m) { return m == 0 ? v_tc01.xy : m == 1 ? v_tc01.zw : m == 2 ? v_tc23.xy : v_tc23.zw; }\n"
    // the normal perturbed by a tangent-space normal map, its frame from the screen derivatives
    "vec3 bump(vec3 n, vec3 p, vec2 uv, vec3 tn) {\n"
    "    vec3 dp1 = dFdx(p), dp2 = SM_DFDY(p);\n"
    "    vec2 du1 = dFdx(uv), du2 = SM_DFDY(uv);\n"
    "    vec3 d2 = cross(dp2, n), d1 = cross(n, dp1);\n"
    "    vec3 t = d2 * du1.x + d1 * du2.x, b = d2 * du1.y + d1 * du2.y;\n"
    "    float m = max(dot(t, t), dot(b, b));\n"
    "    if (m < 1e-20) return n;\n"
    "    float inv = inversesqrt(m);\n"
    "    return normalize(mat3(t * inv, -b * inv, n) * tn);\n"
    "}\n"
    "vec3 g_n, g_spec;\n"
    "float g_rough, g_metal, g_sp, g_ao;\n"
    // u_sss.a > 0: Ultimate's scattering (the albedo blended toward u_sss.rgb by g_sss, claim ult.model.pbr);
    // u_sss.a < 0: Smash 4's soft lighting (u_sss.xyz NU_softLightingParams: the ambient's saturation, its darkening,
    // the lambert's scale; claim sm4sh.model.soft-light): the light is applied after the program (g_soft*)
    "float g_sss = 0.0;\n"
    "float g_shp4 = 1.0;\n"          // shadow_p4() at this fragment, taken once in main (one call site: Metal's compiler gave up on three)
    "vec3 g_env = vec3(0.0);\n"      // the game's fighters (u_amode.y 2): the reflection cube x AO, mixed in by the Fresnel term
    "vec3 g_sssadd = vec3(0.0);\n"   // the game's skin: the scattering colour x M x (ambient + wrapped light), added in linear light
    // u_pbr.w > 0: Smash 4's NU_aoMinGain (rgb packed 8 bits each, + 1) over the normal map's alpha (its occlusion):
    // the colour's tint in the cavities (Mario's skin), normalised to keep the level (claim sm4sh.model.ao-min-gain)
    "vec3 g_aotint = vec3(1.0);\n"
    // RmDraw.s4 (rmodel.h RM_S4*): Smash 4's own fighter shader (research/sm4sh/graphics.md, claim sm4sh.model.shader):
    // its specular colour (rgb) and that colour's tint by the texture (a); the view's character shadow colour
    "uniform int u_s4;\n"
    "uniform vec4 u_s4spec;\n"
    "uniform vec3 u_csc;\n"
    "uniform vec4 u_s4refl;\n"        // NU_reflectionColor (rgb, its tint amount)
    "uniform vec3 u_s4rg;\n"          // the view's reflection colour (light.bin), 0: white
    "uniform vec4 u_s4cube[6];\n"     // the stage's reflection cube, each face's mean (world +X -X +Y -Y +Z -Z); [0].w 0: none
    "vec3 g_s4spec = vec3(0.0), g_s4fres = vec3(0.0), g_s4refl = vec3(0.0);\n"
    "vec4 g_s4vc = vec4(1.0);\n"
    "float g_s4Lx = 1.0, g_s4aoA = 1.0;\n"
    "bool g_soft = false;\n"
    "vec3 g_softA, g_softD;\n"
    "float g_softS;\n"
    // The view's stage lighting (MeshView.amb_mode): x the ambient's kind (0 the stand-in, 1 a sky/ground hemisphere with a
    // fresnel hemisphere: Smash 4, 2 L1 spherical harmonics in world space with the scene's rim colour: Ultimate), y the
    // diffuse light in linear units (encoded before it multiplies the sRGB albedo; the highlight added in linear)
    "uniform ivec2 u_amode;\n"
    "uniform vec3 u_asky, u_agnd, u_fsky, u_fgnd;\n"
    "uniform vec4 u_sh[3], u_srim;\n"
    "uniform vec2 u_fres;\n"          // Smash 4: NU_fresnelParams.x (the exponent - 1), 1 when the material has a fresnel
    "uniform int u_glut;\n"           // a colour grading LUT is bound (MeshView.lut)
    "uniform mediump sampler3D u_lut;\n"
    "uniform mediump sampler2D u_ibl;\n"      // the stage's reflection cube as an atlas (ult_tex.h): six faces per mip row
    "uniform vec3 u_iblr;\n"                  // x the HDR range of its sqrt-encoded colour, y the specular gain, z: bound
    "uniform vec4 u_ufog;\n"
    "uniform vec4 u_s4f;\n"                   // MESH_FOG_S4: the draw's start, end, min, max (max 0: none); u_fogc its colour
    "uniform vec4 u_skys, u_skyc;\n"          // RM_SKYGLOW: the sun's direction and the glow's exponent, the glow's colour
    "uniform mediump sampler2D u_shadow;\n"   // MeshView.shadow: the casters' light-eye positions (rgb), coverage (a)
    "uniform mat4 u_shm;\n"                  // eye space -> the light's clip space
    "uniform vec4 u_shp;\n"                  // the map's size, the light eye's near, 1 / (far - near), w: on
    "uniform vec4 u_bkd, u_bkc;\n"            // RM_BAKED: the sun's direction (world) and the lightmap's gain (8 x), its colour / pi and the scene's gain
    // mesh_set_look: on, the light factors (x specular, x rim, x occlusion strength, + wrap), the rim's colour, the
    // LUT's gain and strength; the grade (MESHLOOK_GLSL)
    "uniform int u_lon;\n"
    "uniform vec4 u_lkl;\n"
    "uniform vec3 u_lkr;\n"
    "uniform vec2 u_lku;\n"
    MESHLOOK_GLSL
    MESH_HUE_GLSL
    "vec3 g_famb = vec3(0.0);\n"     // the ambient at the normal (the rim's colour)
    "float g_knl = 0.0;\n"           // the first light's N.L
    "vec3 amb_at(vec3 ne) {\n"       // the stage ambient for an eye-space direction
    "    vec3 upv = normalize(mat3(u_view) * vec3(0.0, 1.0, 0.0));\n"
    "    if (u_amode.x == 1) return mix(u_agnd, u_asky, dot(ne, upv) * 0.5 + 0.5);\n"
    "    vec4 h = vec4(normalize(ne * mat3(u_view)), 1.0);\n"   // to world (the view's rotation, any uniform scale out)
    "    return max(vec3(dot(u_sh[0], h), dot(u_sh[1], h), dot(u_sh[2], h)), 0.0);\n"
    "}\n"
    // The reflection cube (claim ult.stage.ibl-cube): a world direction and a mip level -> the colour, the cube's faces in the
    // GL layout (+X -X +Y -Y +Z -Z), mip m's face (64 >> m) square at x = face * 64 in its row band; the face's edge texel is
    // the clamp (the mips are blurry enough that the seam doesn't show).
    "vec3 ibl_face(vec3 d, float lod) {\n"
    "    vec3 a = abs(d);\n"
    "    float face;\n"
    "    vec2 uv;\n"
    "    if (a.x >= a.y && a.x >= a.z) { face = d.x > 0.0 ? 0.0 : 1.0; uv = vec2(d.x > 0.0 ? -d.z : d.z, -d.y) / a.x; }\n"
    "    else if (a.y >= a.z) { face = d.y > 0.0 ? 2.0 : 3.0; uv = vec2(d.x, d.y > 0.0 ? d.z : -d.z) / a.y; }\n"
    "    else { face = d.z > 0.0 ? 4.0 : 5.0; uv = vec2(d.z > 0.0 ? d.x : -d.x, -d.y) / a.z; }\n"
    "    uv = uv * 0.5 + 0.5;\n"
    "    float s = 64.0 / exp2(lod), y0 = lod < 0.5 ? 0.0 : lod < 1.5 ? 64.0 : lod < 2.5 ? 96.0 : lod < 3.5 ? 112.0 : 120.0;\n"
    "    vec2 p = vec2(face * 64.0 + clamp(uv.x * s, 0.5, s - 0.5), y0 + clamp(uv.y * s, 0.5, s - 0.5));\n"
    "    vec3 c = texture(u_ibl, p / vec2(384.0, 128.0)).rgb;\n"
    "    return c * c * u_iblr.x;\n"
    "}\n"
    "vec3 ibl_at(vec3 ne, float rough) {\n"   // ne: eye-space direction; the game's lod curve of the roughness (ssbh_wgpu / the dumped shader)
    "    vec3 d = normalize(ne * mat3(u_view));\n"
    "    float lod = clamp(log2(max(2.0 / (rough * rough) - 2.0, 1e-3)) * -0.4545 + 4.0, 0.0, 4.0);\n"
    "    float l0 = floor(lod);\n"
    "    return mix(ibl_face(d, l0), ibl_face(d, min(l0 + 1.0, 4.0)), lod - l0);\n"
    "}\n"
    // The sun's variance shadow (claim ult.shadow.vsm; the dumped shaders: the depth map is boxed to its mean and mean square, P =
    // var / (var + max(depth - mean, 0)^2) with var = m2 - m1^2 + 1e-4, the shadow term P^4). The map holds the casters' light-eye z,
    // so the 3x3 mean is taken here (an empty texel is the far plane). 1 outside the map or with no map.
    "float shadow_p4() {\n"
    "    if (u_shp.w < 0.5) return 1.0;\n"
    "    vec4 sc = u_shm * vec4(v_eye, 1.0);\n"
    "    vec2 uv = sc.xy * 0.5 + 0.5;\n"
    "    if (uv.x < 0.01 || uv.y < 0.01 || uv.x > 0.99 || uv.y > 0.99) return 1.0;\n"
    "    ivec2 b = ivec2(floor(uv * abs(u_shp.x))) - ivec2(1);\n"
    // a projected silhouette (u_shp.z < 0: Melee's lbShadow texture): the casters' coverage, no depth test, so every receiver along
    // the light's line takes it (the game projects the picture through, onto a platform above as well)
    "    if (u_shp.z < 0.0) {\n"
    "        float cv = 0.0;\n"
    "        for (int j = 0; j < 3; j++)\n"
    "            for (int i = 0; i < 3; i++) cv += texelFetch(u_shadow, b + ivec2(i, j), 0).a > 0.5 ? 1.0 : 0.0;\n"
    "        return 1.0 - cv / 9.0;\n"
    "    }\n"
    // (a receiver past the box's far plane, a background piece, is measured at the plane: lit unless a caster covers it)
    "    float nd = min(sc.z * 0.5 + 0.5, 1.0);\n"
    "    float m1 = 0.0, m2 = 0.0;\n"
    "    for (int j = 0; j < 3; j++)\n"
    "        for (int i = 0; i < 3; i++) {\n"
    "            vec4 t = texelFetch(u_shadow, b + ivec2(i, j), 0);\n"
    "            float z = t.a > 0.5 ? clamp((-t.z - u_shp.y) * u_shp.z, 0.0, 1.0) : 1.0;\n"
    "            m1 += z, m2 += z * z;\n"
    "        }\n"
    "    m1 /= 9.0, m2 /= 9.0;\n"
    "    float var = max(m2 - m1 * m1, 0.0) + 1e-4;\n"
    "    float d = max(nd - m1 - 0.002, 0.0);\n"
    "    float p = var / (var + d * d);\n"
    "    p *= p;\n"
    "    return p * p;\n"
    "}\n"
    "float ggx(vec3 n, vec3 v, vec3 l, float r) {\n"
    "    vec3 h = normalize(v + l);\n"
    "    float a = r * r, a2 = a * a, nh = max(dot(n, h), 0.0), nl = max(dot(n, l), 0.0), nv = max(dot(n, v), 1e-3);\n"
    "    float dd = nh * nh * (a2 - 1.0) + 1.0;\n"
    "    float k = (r + 1.0) * (r + 1.0) / 8.0;\n"
    "    float g = nl / (nl * (1.0 - k) + k) * nv / (nv * (1.0 - k) + k);\n"
    "    return a2 / max(3.14159 * dd * dd, 1e-6) * g / max(4.0 * nv * max(nl, 1e-3), 1e-3);\n"   // x N.L by the caller
    "}\n"
    // Smash 4's fighter light (texas_cross.82 soft, .63 lambert, .75 ramp, in gamma space): the ambient a sky/ground
    // hemisphere over the world up, the key light (light 0) by N.L, through the diffuse ramp at 0.5 - 0.5 N.L, or soft
    // (the shadow side keeps 1 - y (1 - the shadow colour) of it, smoothed over N.L in [0, z]), the other lights by N.L;
    // RAS0 = that sum (the stage program's clamp(colour x light) is the game's); the highlight (Blinn-Phong) and the
    // fresnel (the sky's colour x (1 - N.V)^(1 + p), fading only on normals facing down) are screen-blended after the
    // program (s4_finish).
    "void s4_light(vec3 n) {\n"
    "    vec3 v = normalize(-v_eye);\n"
    "    vec3 upv = normalize(mat3(u_view) * vec3(0.0, 1.0, 0.0));\n"
    "    float h = dot(n, upv) * 0.5 + 0.5;\n"
    "    vec3 A = u_amode.x != 0 ? mix(u_agnd, u_asky, h) : u_amb.rgb * u_ambient * mix(0.55, 1.0, h);\n"
    "    vec3 kl = vec3(0.0, 0.0, 1.0), kcol = vec3(0.0), fill = vec3(0.0);\n"
    "    float knl = 0.0;\n"
    "    for (int i = 0; i < 8; i++) {\n"
    "        vec3 l, col;\n"
    "        float att = 1.0;\n"
    "        if (u_nl == 0) {\n"
    "            if (i > 0) break;\n"
    "            l = normalize(mat3(u_view) * u_light_dir);\n"
    "            col = u_light_col;\n"
    "        } else {\n"
    "            if (i >= u_nl) break;\n"
    "            int fl = int(u_lcol[i].w + 0.5);\n"
    "            if ((fl & 1) == 0) continue;\n"
    "            col = u_lcol[i].rgb;\n"
    "            if (u_lpos[i].w > 0.5) {\n"
    "                vec3 lp = (u_view * vec4(u_lpos[i].xyz, 1.0)).xyz, d = lp - v_eye;\n"
    "                float dist = length(d);\n"
    "                l = d / max(dist, 1e-6);\n"
    "                float c = dot(-l, normalize(mat3(u_view) * u_ldir[i]));\n"
    "                att = max(u_la[i].x + u_la[i].y * c + u_la[i].z * c * c, 0.0) / max(u_lk[i].x + u_lk[i].y * dist + u_lk[i].z * dist * dist, 1e-6);\n"
    "            } else {\n"
    "                l = normalize(mat3(u_view) * u_lpos[i].xyz);\n"
    "            }\n"
    "        }\n"
    "        float nl = dot(n, l);\n"
    "        if (u_lon != 0 && u_lkl.w != 0.0) nl = (nl + u_lkl.w) / (1.0 + u_lkl.w);\n"   // the look's wrap
    "        if (i == 0) kl = l, kcol = col * att, knl = nl;\n"
    "        else fill += col * att * max(nl, 0.0);\n"
    "    }\n"
    "    g_knl = max(knl, 0.0);\n"
    "    vec3 csc = u_csc.r + u_csc.g + u_csc.b > 0.0 ? u_csc : vec3(0.3);\n"
    "    vec3 key;\n"
    "    if ((u_s4 & 2) != 0) {\n"
    "        float t = clamp(knl / max(u_sss.z, 1e-4), 0.0, 1.0);\n"
    "        vec3 L = mix(1.0 - u_sss.y * (1.0 - csc), vec3(1.0), t * t * (3.0 - 2.0 * t));\n"
    "        g_s4Lx = L.x;\n"
    "        key = kcol * L;\n"
    "    } else if ((u_s4 & 4) != 0) {\n"
    "        float w = float(textureSize(u_ptex, 0).x);\n"
    "        key = kcol * texture(u_ptex, vec2(clamp(0.5 - 0.5 * knl, 0.5 / w, 1.0 - 0.5 / w), 0.5)).rgb;\n"
    "    } else {\n"
    "        key = kcol * max(knl, 0.0);\n"
    "    }\n"
    "    g_s4vc = u_chan == 3 ? v_vcol : vec4(1.0);\n"
    "    g_ras0 = vec4(min(A + key + fill, vec3(4.0)), 1.0) * g_s4vc;\n"
    "    if ((u_s4 & 8) != 0) g_ras0 = g_s4vc;\n"   // unlit
    "    vec3 hv = normalize(v + kl);\n"
    "    g_s4spec = (u_s4 & 8) != 0 ? vec3(0.0) : u_s4spec.rgb * kcol * pow(max(dot(n, hv), 0.001), u_pbr.x);\n"
    "    float nv = clamp(dot(n, v), 0.0, 1.0);\n"
    "    vec3 fs = u_amode.x == 1 ? u_fsky : u_amb.rgb * u_ambient;\n"
    "    g_s4fres = u_fres.y > 0.5 ? u_rim.rgb * fs * pow(1.0 - nv, 1.0 + u_fres.x) * clamp(dot(n, upv) + 1.0, 0.0, 1.0) : vec3(0.0);\n"
    // the reflection: the stage's cube map isn't imported; the ambient hemisphere in the reflected direction stands in
    "    if ((u_s4 & 16) != 0) {\n"
    "        vec3 r = reflect(-v, n);\n"
    "        vec3 env = u_amode.x != 0 ? mix(u_agnd, u_asky, dot(r, upv) * 0.5 + 0.5) : u_amb.rgb * u_ambient;\n"
    // (the stage's cube where it has one: its faces' means blended by the reflected ray's world axes, claim sm4sh.model.reflection)
    "        if (u_s4cube[0].w > 0.0) {\n"
    "            vec3 rw = normalize(r * mat3(u_view)), q = rw * rw;\n"
    "            env = q.x * (rw.x > 0.0 ? u_s4cube[0].rgb : u_s4cube[1].rgb) + q.y * (rw.y > 0.0 ? u_s4cube[2].rgb : u_s4cube[3].rgb)\n"
    "                + q.z * (rw.z > 0.0 ? u_s4cube[4].rgb : u_s4cube[5].rgb);\n"
    "        }\n"
    "        g_s4refl = u_s4refl.rgb * (u_s4rg.r + u_s4rg.g + u_s4rg.b > 0.0 ? u_s4rg : vec3(1.0)) * env;\n"
    "    }\n"
    "    g_famb = A;\n"
    "    g_n = n;\n"
    "    if (u_cap == 1) g_ras0 = g_s4vc;\n"   // the albedo: no light taken
    "}\n"
    // After the program: the soft light's saturation on the shadow side (the texture's colour pushed from its own maximum
    // by x), then the highlight and fresnel (each tinted by the texture's colour by their colours' alpha) screen-blended,
    // the vertex colour's half on them (the game's highlight colours carry the vertex colour, its result the doubled one).
    "vec3 s4_finish(vec3 c) {\n"
    "    vec3 a = (u_has_tex & 1) != 0 ? g_alb : vec3(1.0);\n"
    "    float mx = max(a.r, max(a.g, a.b));\n"
    "    if ((u_s4 & 2) != 0 && u_cap != 1) c *= max(1.0 + (a - mx) * u_sss.x * (1.0 - g_s4Lx), vec3(0.0));\n"
    "    float spk = u_lon != 0 ? u_lkl.x : 1.0;\n"
    "    vec4 lr = u_lon != 0 ? vec4(u_lkr, u_lkl.y) : vec4(1.0);\n"
    "    vec3 E = (g_s4fres * ((a - mx) * (u_rim.a / 0.15) + 1.0) * lr.rgb * lr.a + g_s4spec * ((a - mx) * u_pbr.z + 1.0) * spk\n"
    "              + g_s4refl * ((a - mx) * u_s4refl.a + 1.0) * spk) * g_s4vc.rgb * 0.5 * g_s4aoA;\n"
    "    E = max(E, vec3(0.0));\n"
    "    g_spec = E * g_s4vc.rgb;\n"
    "    if (u_cap == 1) return c;\n"
    // The highlight layer (mesh_set_capture SPECULAR: the highlight alone, added in linear light by the portraits'
    // composite): the highlight and the reflection without the fresnel (the composite's rim stands in for it, as for
    // the other games), as the linear light the game's gamma-space screen blend adds over this colour. (Taking E as it
    // is added a broad gamma-space sheen in linear light: Smash 4's portraits washed out; research/sm4sh/graphics.md.)
    "    if (u_cap == 5) {\n"
    "        vec3 H = max((g_s4spec * ((a - mx) * u_pbr.z + 1.0) + g_s4refl * ((a - mx) * u_s4refl.a + 1.0)) * g_s4vc.rgb * 0.5 * g_s4aoA, vec3(0.0)) * g_s4vc.rgb;\n"
    "        vec3 b = clamp(c, 0.0, 1.0);\n"
    "        g_spec = max(rc_lin(b * clamp(1.0 - H, 0.0, 1.0) + min(H, vec3(1.0))) - rc_lin(b), vec3(0.0));\n"
    "    }\n"
    "    return c * clamp(1.0 - E, 0.0, 1.0) + E * g_s4vc.rgb;\n"
    "}\n"
    "void pixel_light() {\n"
    "    vec3 n = normalize(v_en);\n"
    "    if (!gl_FrontFacing) n = -n;\n"
    "    if (u_pmap.x >= 0) {\n"
    "        vec4 nt = texture(u_ntex, slot_tc(u_pmap.x));\n"
    "        vec2 xy = nt.rg * 2.0 - 1.0;\n"
    "        if (u_pbr.w > 0.5) {\n"
    "            float pk = u_pbr.w - 1.0;\n"
    "            vec3 gm = vec3(floor(pk / 65536.0), mod(floor(pk / 256.0), 256.0), mod(pk, 256.0)) / 255.0;\n"
    "            if (u_s4 != 0) {\n"   // Smash 4: the occlusion lifted by NU_aoMinGain, on the colour and the highlight
    "                g_aotint = clamp(nt.a * (1.0 - gm) + gm, 0.0, 1.0);\n"
    "                g_s4aoA = clamp(nt.a * (1.0 - u_pbr.y) + u_pbr.y, 0.0, 1.0);\n"
    "            } else {\n"
    "                float ao = pow(nt.a, 2.2), gl = dot(gm, vec3(0.2126, 0.7152, 0.0722));\n"
    "                g_aotint = pow(((1.0 - gm) * ao + gm) / max((1.0 - gl) * ao + gl, 1e-3), vec3(1.0 / 2.2));\n"
    "            }\n"
    "        }\n"
    "        n = bump(n, v_eye, slot_tc(u_pmap.x), vec3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0))));\n"
    "    }\n"
    "    if (u_s4 != 0) { s4_light(n); return; }\n"
    "    vec4 prm = u_pmap.y >= 0 ? texture(u_ptex, slot_tc(u_pmap.y)) : vec4(u_pbr.y, u_pbr.x, 1.0, u_pbr.z);\n"
    "    g_metal = prm.r, g_rough = clamp(prm.g, 0.05, 1.0), g_ao = prm.b, g_sp = prm.a;\n"
    // the game's fighter program's material flags (CustomBoolean1 / 3 / 4, sss2.z bits 1 / 2 / 4; claim ult.shader.fighter-flags): PRM.a drives F0
    // only when boolean 1 is set, else the program takes 0.1699 (F0 0.034)
    "    if (u_amode.y == 2 && (int(u_sss2.z) & 1) != 0) g_sp = 0.1699;\n"
    "    float sss = 0.0;\n"
    "    bool sssg = false;\n"
    "    if (u_sss.a > 0.0) sss = prm.r * u_sss.a, g_metal = 0.0, g_sss = sss, sssg = u_sss2.y > 0.5 && u_amode.y != 0;\n"
    "    if (sssg) g_sss = 0.0, sss = min(sss, 1.0);\n"
    "    g_soft = u_sss.a < 0.0;\n"
    "    vec3 v = normalize(-v_eye);\n"
    "    vec3 upv = normalize(mat3(u_view) * vec3(0.0, 1.0, 0.0));\n"
    "    float up = dot(n, upv) * 0.5 + 0.5;\n"
    "    vec3 diff = u_amb.rgb * u_ambient * mix(0.55, 1.0, up);\n"   // sky from above, a dimmer ground
    "    if (u_amode.x != 0) g_famb = amb_at(n), diff = u_amb.rgb * g_famb;\n"
    "    vec3 amb0 = diff, sdir = vec3(0.0), sscat = vec3(0.0);\n"
    "    if (sssg) diff *= 1.0 - sss;\n"
    // the game's fighters (MeshView.game_light): the occlusion (PRM b) on the ambient only, the direct light unoccluded (the fighter shaders)
    "    if (u_amode.y == 2) diff *= g_ao;\n"
    "    float slam = 0.0;\n"
    "    vec3 spec = vec3(0.0);\n"
    "    float shk = u_cap == 6 || u_shp.x < 0.0 ? 1.0 : g_shp4;\n"   // (u_shp.x < 0: the receiving materials only, MeshView.shadow_p)
    "    for (int i = 0; i < 8; i++) {\n"
    "        vec3 l, col;\n"
    "        float att = 1.0;\n"
    "        if (u_nl == 0) {\n"
    "            if (i > 0) break;\n"
    "            l = normalize(mat3(u_view) * u_light_dir);\n"
    "            col = u_light_col;\n"
    "        } else {\n"
    "            if (i >= u_nl) break;\n"
    "            int fl = int(u_lcol[i].w + 0.5);\n"
    "            if ((fl & 1) == 0) continue;\n"
    "            col = u_lcol[i].rgb;\n"
    "            if (u_lpos[i].w > 0.5) {\n"
    "                vec3 lp = (u_view * vec4(u_lpos[i].xyz, 1.0)).xyz, d = lp - v_eye;\n"
    "                float dist = length(d);\n"
    "                l = d / max(dist, 1e-6);\n"
    "                float c = dot(-l, normalize(mat3(u_view) * u_ldir[i]));\n"
    "                att = max(u_la[i].x + u_la[i].y * c + u_la[i].z * c * c, 0.0) / max(u_lk[i].x + u_lk[i].y * dist + u_lk[i].z * dist * dist, 1e-6);\n"
    "            } else {\n"
    "                l = normalize(mat3(u_view) * u_lpos[i].xyz);\n"
    "            }\n"
    "        }\n"
    "        if (i == 0) col *= shk;\n"   // the key light is the sun: the fighters' shadow
    "        float nl = max(dot(n, l), 0.0);\n"
    "        if (i == 0) g_knl = nl;\n"
    "        if (u_lon != 0 && u_lkl.w != 0.0) nl = max((dot(n, l) + u_lkl.w) / (1.0 + u_lkl.w), 0.0);\n"   // the look's wrap
    // scattering wraps the light past the terminator and tints it
    "        float wl = max((dot(n, l) + sss * 0.5) / (1.0 + sss * 0.5), 0.0);\n"
    "        if (sssg) {\n"   // ref: the fighters' fragment shaders: albedo x (1 - M) x direct, colour x M x wrap(N.L x CV30.y)
    "            diff += col * nl * att * (1.0 - sss);\n"
    "            sscat += col * att * clamp(dot(n, l) * u_sss2.x * 0.5 + 0.5, 0.0, 1.0);\n"
    "        } else diff += col * mix(nl, wl, min(sss, 1.0)) * att;\n"
    "        float sl = clamp(nl / max(u_sss.z, 0.05), 0.0, 1.0);\n"
    "        if (g_soft) sdir += col * sl * att, slam = max(slam, sl * min(att, 1.0));\n"
    "        spec += col * ggx(n, v, l, g_rough) * nl * att;\n"
    "    }\n"
    "    float occ = mix(1.0, g_ao, 0.85) * (1.0 - g_metal * 0.9);\n"
    "    if (u_lon != 0) occ = mix(1.0, g_ao, clamp(0.85 * u_lkl.z, 0.0, 1.0)) * (1.0 - g_metal * 0.9), spec *= u_lkl.x;\n"
    "    if (u_amode.y == 2) occ = 1.0 - g_metal;\n"
    "    diff *= occ;\n"
    "    if (sssg) g_sssadd = u_sss.rgb * sss * (amb0 * (u_amode.y == 2 ? g_ao : mix(1.0, g_ao, 0.85)) + sscat);\n"
    "    vec4 vc = u_chan == 3 ? v_vcol : vec4(1.0);\n"
    "    g_ras0 = vec4(clamp(diff, 0.0, 1.0), 1.0) * vc;\n"
    "    if (u_amode.y != 0) g_ras0 = vec4(min(pow(max(diff, vec3(0.0)), vec3(1.0 / 2.2)), vec3(2.0)), 1.0) * vc;\n"
    "    if (g_soft) {\n"   // the program takes the light as 1; main() lights its result (soft_light)
    "        g_softA = amb0 * max(1.0 - 0.5 * u_sss.y, 0.0) * occ * vc.rgb, g_softD = sdir * occ * vc.rgb, g_softS = slam;\n"
    "        g_ras0 = vec4(1.0, 1.0, 1.0, vc.a);\n"
    "    }\n"
    "    g_n = n;\n"
    // the environment's reflection: the ambient sky in the reflected direction, dimmer the rougher
    "    vec3 r = reflect(-v, n);\n"
    "    vec3 env = u_amb.rgb * u_ambient * mix(0.5, 1.4, dot(r, upv) * 0.5 + 0.5) * (1.0 - g_rough * 0.7);\n"
    "    if (u_amode.x != 0) env = amb_at(r) * (1.0 - g_rough * 0.7);\n"
    "    if (u_amode.x == 2 && u_iblr.z > 0.5) env = ibl_at(r, g_rough) * u_iblr.y;\n"
    "    g_spec = spec + env * mix(0.35, 1.0, g_ao) * mix(0.4, 1.0, g_metal) * (u_lon != 0 ? u_lkl.x : 1.0);\n"
    // the game's fighters: the cube x AO replaces the colour by the Fresnel term (main), the direct highlight alone is added
    "    if (u_amode.y == 2) g_spec = spec * (u_lon != 0 ? u_lkl.x : 1.0), g_env = env * g_ao;\n"
    "    if (u_cap == 1) g_ras0 = vc, g_spec = vec3(0.0);\n"   // the albedo: no light taken
    "}\n"
    // Smash 4's soft lighting on the program's colour: the ambient tinted by the colour's own saturation pushed by
    // u_sss.x (Smash Forge's SoftLighting: mix(luminance, colour, x), here normalised to the luminance so it changes
    // the hue and saturation, not the level), the direct light's lambert stretched by u_sss.z. In the albedo capture,
    // the same at an average light, divided by a white's level there (as the GameCube/Wii channels: mesh.h). The tint
    // shows where the light doesn't reach (Smash Forge mixes the tinted ambient and the direct light by the lambert):
    // the lit side keeps the colour's own hue.
    "vec3 soft_light(vec3 c) {\n"
    "    vec3 cl = rc_lin(c);\n"
    "    float lu = dot(cl, vec3(0.2126, 0.7152, 0.0722));\n"
    "    vec3 t = pow(max(mix(vec3(lu), cl, u_sss.x), vec3(0.0)) / max(lu, 1e-4), vec3(1.0 / 2.2));\n"
    "    if (u_cap == 1) {\n"
    "        float a = dot(u_amb.rgb * u_ambient, vec3(0.2126, 0.7152, 0.0722)) * 0.8 * max(1.0 - 0.5 * u_sss.y, 0.0);\n"
    "        float d = 0.5 * dot(u_light_col, vec3(0.2126, 0.7152, 0.0722));\n"
    "        return c * (a * mix(t, vec3(1.0), 0.5) + d) / max(a + d, 1e-4) * pow(-u_sss.a, 1.0 / 2.2);\n"
    "    }\n"
    "    return c * (g_softA * mix(t, vec3(1.0), g_softS) + g_softD) * pow(-u_sss.a, 1.0 / 2.2);\n"
    "}\n"
    "vec4 staged() {\n"
    "    vec4 T[4];\n"
    // RM_TG_PROJ maps divide per pixel (a projected texture); the projection's third row is a ripple's phase (MeshView.tex_proj:
    // the lookup shifts sideways by its sine, a 400th of the target's width at most; 0 none)
    "    vec2 pc = v_pq.xy / (abs(v_pq.z) > 1e-6 ? v_pq.z : 1e-6);\n"
    "    pc.x += 0.0025 * sin(v_pq.w);\n"
    "    T[0] = (u_has_tex & 1) != 0 ? texture(u_tex0, u_texgen.x == 3 ? pc : v_tc01.xy) : vec4(1.0);\n"
    // Ultimate's scattering: the albedo toward the scattering colour (linear), before the recolour
    "    if (g_sss > 0.0) T[0].rgb = rc_srgb(mix(rc_lin(T[0].rgb), u_sss.rgb, min(g_sss, 1.0)));\n"
    "    T[0].rgb *= g_aotint;\n"
    "    T[1] = (u_has_tex & 2) != 0 ? texture(u_tex1, u_texgen.y == 3 ? pc : v_tc01.zw) : vec4(1.0);\n"
    "    T[2] = (u_has_tex & 4) != 0 ? texture(u_tex2, u_texgen.z == 3 ? pc : v_tc23.xy) : vec4(1.0);\n"
    "    T[3] = (u_has_tex & 8) != 0 ? texture(u_tex3, u_texgen.w == 3 ? pc : v_tc23.zw) : vec4(1.0);\n"
    // each colour layer recoloured before the program blends it (u_rc: the maps whose textures have region maps)
    "    if ((u_rc & 1) != 0) T[0].rgb = recolor(T[0].rgb, 0, v_tc01.xy), g_rid = g_lr;\n"
    "    if ((u_rc & 2) != 0) { T[1].rgb = recolor(T[1].rgb, 1, v_tc01.zw); if (g_lr != 0 && T[1].a > 0.5) g_rid = g_lr; }\n"
    "    if ((u_rc & 4) != 0) T[2].rgb = recolor(T[2].rgb, 2, v_tc23.xy);\n"   // (emission layers: never the region shown)
    "    if ((u_rc & 8) != 0) T[3].rgb = recolor(T[3].rgb, 3, v_tc23.zw);\n"
    "    g_alb = T[0].rgb;\n"
    "    vec4 last = vec4(1.0);\n"
    // a specialised program (mesh_prog): the stages unrolled, their selectors constants
    "#ifdef SPEC\n"
    "    SPEC_STAGES\n"
    "#else\n"
    "    for (int s = 0; s < 12; s++) {\n"
    "        if (s >= u_nst) break;\n"
    "        ivec4 so = u_so[s];\n"
    "        vec4 tx = vec4(1.0);\n"
    "        if (so.z == 0) tx = T[0]; else if (so.z == 1) tx = T[1]; else if (so.z == 2) tx = T[2]; else if (so.z == 3) tx = T[3];\n"
    "        if (so.w != 0) tx = tev_swap(tx, so.w);\n"
    "        vec4 k = u_sk[s];\n"
    "        ivec4 ci = u_sc[s], ai = u_sa[s];\n"
    "        vec3 ca = sin_c(ci.x, tx, k), cb = sin_c(ci.y, tx, k), cc = sin_c(ci.z, tx, k);\n"
    "        vec3 l = mix(ca, cb, cc);\n"
    "        vec3 d = sin_c(ci.w, tx, k);\n"
    "        vec3 c = (((so.x & 3) == 2 ? stage_add_lin(ca, cb, cc, d) : (so.x & 3) == 1 ? d - l : d + l) + tev_bias(so.x)) * tev_scale(so.x);\n"
    "        if ((so.x & 64) != 0) c = u_glut == 2 ? max(c, vec3(0.0)) : clamp(c, 0.0, 1.0);\n"   // (an HDR scene keeps what is above 1: emission)
    "        float la = mix(sin_a(ai.x, tx, k), sin_a(ai.y, tx, k), sin_a(ai.z, tx, k));\n"
    "        float da = sin_a(ai.w, tx, k);\n"
    "        float a = (((so.y & 3) == 1 ? da - la : da + la) + tev_bias(so.y)) * tev_scale(so.y);\n"
    "        if ((so.y & 64) != 0) a = clamp(a, 0.0, 1.0);\n"
    "        R[s] = vec4(c, a);\n"
    "        last = R[s];\n"
    "    }\n"
    "#endif\n"
    "    return u_glut == 2 ? vec4(max(last.rgb, vec3(0.0)), clamp(last.a, 0.0, 1.0)) : clamp(last, 0.0, 1.0);\n"
    "}\n"
    // Battlefield's water, falls and moya (the dumped fragment shaders a1b3a90a / 4f7f5845 / 3f570e33; claim ult.shader.water-layers): the vertex colour (colorSet1 x2) lifted
    // toward the level z by Texture0's red x its gain x the mask weight w (the water's own lookup shifted by Texture4's xy - 0.5 times CustomFloat4), then Texture1 and
    // Texture10 laid over by their alphas x the weights x and y (colorSet5 x3, per vertex in v_wt), all x the baked lightmap x 8 x the scene's gain; linear light, encoded at the end
    "vec4 pool_frag() {\n"
    "    vec2 a = texture(u_tex0, v_tc01.xy).xy, b = texture(u_tex1, v_tc01.zw).xy;\n"
    "    vec2 xy = (a + b - 1.0) * u_pbr.x;\n"
    "    vec3 tn = vec3(xy, sqrt(max(1.0 - dot(xy, xy), 0.05)));\n"
    "    vec3 n = bump(normalize(v_en), v_eye, v_tc01.xy, tn);\n"
    "    vec3 vv = normalize(-v_eye);\n"
    "    float nv = max(dot(n, vv), 0.0);\n"
    "    vec3 f0 = vec3(u_pbr.z);\n"
    "    vec3 f = f0 + (1.0 - f0) * pow(1.0 - nv, 5.0);\n"
    "    vec3 env = u_iblr.z > 0.5 ? ibl_at(reflect(-vv, n), max(u_sss2.x, 0.04)) : vec3(0.5, 0.6, 0.8);\n"
    "    vec3 c = env * f * u_pbr.y * u_sss.rgb + u_rim.rgb * u_sss.a;\n"
    "    c = pow(clamp(c, 0.0, u_pbr.w), vec3(1.0 / 2.2));\n"
    "    float al = (u_flags & 0) != 0 ? 1.0 : clamp(u_rim.a, 0.0, 1.0);\n"
    "    return u_glut == 2 ? vec4(c, al) : vec4(clamp(c, 0.0, 1.0), al);\n"
    "}\n"
    "vec4 water_frag() {\n"
    "    if (u_pbr.w > 0.5) return pool_frag();\n"
    "    vec4 wt = v_wt * (2.0 / 127.0);\n"
    "    vec2 d = vec2(0.0);\n"
    "    if (u_pbr.x != 0.0 && u_pmap.x >= 0) d = (texture(u_ntex, slot_tc(u_pmap.x)).xy - 0.5) * u_pbr.x;\n"
    "    float mk = pow(max(texture(u_tex0, v_tc01.xy - d).r, 0.0), 2.2) * u_pbr.y;\n"
    "    vec3 c = mix(pow(max(v_vcol.rgb, vec3(0.0)), vec3(2.2)), vec3(wt.z), mk * wt.w);\n"
    "    vec4 t1 = texture(u_tex1, v_tc01.zw);\n"
    "    c = mix(c, pow(max(t1.rgb, vec3(0.0)), vec3(2.2)), t1.a * wt.x);\n"
    "    vec4 t2 = texture(u_tex2, v_tc23.xy);\n"
    "    c = mix(c, pow(max(t2.rgb, vec3(0.0)), vec3(2.2)), t2.a * wt.y);\n"
    "    c *= pow(max(texture(u_tex3, v_tc23.zw).rgb, vec3(0.0)), vec3(2.2)) * (8.0 * u_pbr.z);\n"
    "    c = pow(c, vec3(1.0 / 2.2));\n"
    "    return u_glut == 2 ? vec4(c, clamp(v_vcol.a, 0.0, 1.0)) : vec4(clamp(c, 0.0, 1.0), clamp(v_vcol.a, 0.0, 1.0));\n"
    "}\n"
    // the traced lines (mesh_set_wire_trace): the straight segments of the grid cell the surface point p is in, each seen along the eye ray
    // through p (E the eye, both in the line space): covered where the ray passes within half the width (pixels) of a segment whose nearest
    // point is at most `front` in front of the surface or `back` behind it (so a line floats a little off the surface and still shows, and
    // one behind the nearest surface stays hidden), its ends tapered; a slow drift of each segment's place and direction on the clock
    "vec4 wtr_t(int i) {\n"   // (MESH_WIN_ANC_W wide; kept inside the texture, whatever the data says)
    "    ivec2 sz = textureSize(u_wtrd, 0);\n"
    "    i = clamp(i, 0, sz.x * sz.y - 1);\n"
    "    return texelFetch(u_wtrd, ivec2(i % sz.x, i / sz.x), 0);\n"
    "}\n"
    "float wtr_cov(vec3 p, vec3 E, float wpx) {\n"
    "    vec3 r = p - E;\n"
    "    float tp = max(length(r), 1e-6);\n"
    "    r /= tp;\n"
    "    float apx = max(max(length(dFdx(r)), length(SM_DFDY(r))), 1e-7);\n"   // (radians a pixel)
    "    ivec3 dm = ivec3(u_wtr[1].xyz + 0.5);\n"
    "    ivec3 ci = ivec3(floor((p - u_wtr[0].xyz) / u_wtr[0].w));\n"
    "    if (any(lessThan(ci, ivec3(0))) || any(greaterThanEqual(ci, dm))) return 0.0;\n"
    "    vec4 h = wtr_t(int(u_wtr[1].w + 0.5) + ci.x + dm.x * (ci.y + dm.y * ci.z));\n"
    "    int st = int(h.x + 0.5), n = int(h.y + 0.5);\n"
    "    float cov = 0.0, fr = u_wtr[2].x, bk = u_wtr[2].y, tq = u_wtr[2].z;\n"
    "    for (int i = 0; i < 96; i++) {\n"
    "        if (i >= n) break;\n"
    "        vec4 A = wtr_t(st + 2 * i), B = wtr_t(st + 2 * i + 1);\n"
    "        vec3 c = A.xyz, d = B.xyz;\n"
    "        float L = A.w;\n"
    "        if (u_wtr[3].y > 0.0 || u_wtr[3].w > 0.0) {\n"   // (the drift: a slow wobble of the place and the direction, each line its own phase)
    "            float t = u_wtr[3].x * u_wtr[3].z + B.w * 6.2832;\n"
    "            c += u_wtr[3].y * vec3(sin(t), sin(t * 1.31 + B.w * 17.0), sin(t * 0.77 + B.w * 29.0));\n"
    "            d = normalize(d + u_wtr[3].w * vec3(sin(t * 0.89 + B.w * 37.0), sin(t * 1.13 + B.w * 41.0), sin(t * 0.71 + B.w * 53.0)));\n"
    "        }\n"
    "        vec3 w0 = E - c;\n"
    "        float b = dot(r, d), d0 = dot(r, w0), e0 = dot(d, w0);\n"
    "        float s0 = (e0 - b * d0) / max(1.0 - b * b, 1e-5);\n"   // (the segment's parameter nearest the ray, unclamped)
    "        float s = clamp(s0, -L, L);\n"
    "        vec3 q = c + d * s;\n"
    "        float t = dot(q - E, r);\n"
    "        float dist = length(E + r * t - q);\n"
    "        float dpx = dist / max(t * apx, 1e-7);\n"
    "        float dz = t - tp;\n"   // (the line's depth less the surface's: < 0 in front)
    "        float g = smoothstep(-fr, -0.7 * fr, dz) * (1.0 - smoothstep(0.5 * bk, bk, dz));\n"
    "        float e = 1.0 - smoothstep(L * (1.0 - tq), L, abs(s0));\n"
    "        cov = max(cov, (1.0 - smoothstep(wpx * 0.5 - 0.5, wpx * 0.5 + 0.5, dpx)) * g * max(e, 0.0));\n"
    "    }\n"
    "    return cov;\n"
    "}\n"
    "void main() {\n"
    "    if (u_cap == 10) { o_col = v_anc + vec4(v_opos, 0.0); return; }\n"   // (the wire-in's anchor pass; its corners pass)
    "    if (u_clipy.x > 0.5 && ((v_eye - u_view[3].xyz) * mat3(u_view)).y < u_clipy.y) discard;\n"   // (a rigid view: eye -> world)
    "    vec4 c;\n"
    "    g_ras0 = v_shade;\n"
    "    g_ras1 = v_ras1;\n"
    "    if ((u_flags & (65536 | 1048576)) != 0 && u_cap != 6) g_shp4 = shadow_p4();\n"
    "    if ((u_flags & 65536) != 0 && u_cap != 6) pixel_light();\n"
    "    if ((u_flags & 524288) != 0) {\n"
    "        c = water_frag();\n"
    "    } else if ((u_flags & 16384) != 0) {\n"
    // the highlight layer of a GameCube/Wii program: channel 1 (the specular light) as the program uses it (scaled by a
    // constant or a texture, clamped), the colour with it less the colour without it. Not channel 1 itself: Melee's
    // Donkey Kong's fur and Kirby's face scale it down a lot. (A loop, not two calls: the program is inlined once.)
    "        int np = u_cap == 5 && (u_flags & 65536) == 0 ? 2 : 1;\n"
    "        vec4 cw = vec4(0.0);\n"
    "        for (int k = 0; k < np; k++) {\n"
    "            c = staged();\n"
    "            if (k == 0) cw = c;\n"
    "            g_ras1.rgb = vec3(0.0);\n"
    "        }\n"
    "        if (np == 2) g_hl = max(cw.rgb - c.rgb, vec3(0.0)), c = cw;\n"
    // the sky dome's sun glow (claim ult.stage.sky-glow): the dumped vertex shader's pow(clamp(dot(V, sun)), exponent) x the glow colour, V the
    // direction from the fragment to the eye in world space, added in linear light to the sky texture
    "        if ((u_flags & 131072) != 0 && u_skyc.w > 0.5) {\n"
    "            vec3 vw = normalize(-(v_eye * mat3(u_view)));\n"
    "            float gl = pow(clamp(dot(vw, u_skys.xyz), 0.0, 1.0), u_skys.w);\n"
    "            c.rgb = pow(pow(max(c.rgb, vec3(0.0)), vec3(2.2)) + gl * u_skyc.rgb, vec3(1.0 / 2.2));\n"
    "        }\n"
    // a baked-lightmap stage material (claim ult.stage.baked-light; the dumped shader of the floating platforms): colour = albedo x
    // (lightmap x 8 + N.L x sun colour / pi), in linear light; c is albedo x lightmap here (encoded), g_alb the albedo
    "        if ((u_flags & 262144) != 0 && u_bkc.a > 0.0) {\n"
    // the shader's variance shadow term P (a 4th power of the Chebyshev bound on the shadow map) is replaced by the self-shadow only: a surface
    // turned from the sun is in shadow (P = 0), one facing it is lit; the sun's term takes P, the whole sum takes clamp(P + 0.5) (claim ult.stage.baked-shadow)
    "            float ndl = dot(g_n, normalize(mat3(u_view) * u_bkd.xyz));\n"
    "            float shp = (u_bkc.a > 0.0 ? smoothstep(-0.02, 0.12, ndl) : 1.0) * g_shp4;\n"
    "            vec3 lin = pow(max(c.rgb, vec3(0.0)), vec3(2.2)) * u_bkc.a * u_bkd.w;\n"
    "            lin += pow(max(g_alb, vec3(0.0)), vec3(2.2)) * u_bkc.rgb * max(ndl, 0.0) * shp * u_bkc.a;\n"
    "            lin *= clamp(shp + 0.5, 0.0, 1.0);\n"
    "            if (u_chan == 3) lin *= pow(max(v_vcol.rgb, vec3(0.0)), vec3(2.2)) * 2.0;\n"   // the vertex shader's colorSet1 x2 (claim ult.shader.baked-vcol)
    "            c.rgb = pow(lin, vec3(1.0 / 2.2));\n"
    "            g_spec = vec3(0.0);\n"
    "        }\n"
    // an unlit stage material that takes the fighters' shadow (RM_SHADOW_RECV, claim ult.shadow.stage-recv): x clamp(P^4 + the scene's floor) in
    // linear light, the floor riding on the map's on flag (MeshView.shadow_p[3] = 1 + floor)
    "        if ((u_flags & 1048576) != 0 && u_shp.w > 0.5 && u_cap == 0) c.rgb *= pow(clamp(g_shp4 + u_shp.w - 1.0, 0.0, 1.0), 1.0 / 2.2);\n"
    "        if (g_soft) c.rgb = soft_light(c.rgb);\n"
    "        if ((u_flags & 65536) != 0 && u_s4 != 0) c.rgb = s4_finish(c.rgb);\n"
    "        else if ((u_flags & 65536) != 0 && u_cap != 1) {\n"
    // F0 from the specular (0.5 -> 0.04) and the metal's albedo (map 0's colour)
    "            vec3 alb = (u_has_tex & 1) != 0 ? g_alb : vec3(1.0);\n"
    "            vec3 f0 = mix(vec3(0.16 * g_sp * g_sp), alb, g_metal);\n"
    "            float nv = max(dot(g_n, normalize(-v_eye)), 0.0);\n"
    "            vec3 f = f0 + (max(vec3(1.0 - g_rough), f0) - f0) * pow(1.0 - nv, 5.0) * 0.5;\n"
    "            if (u_cap == 5) g_spec = g_spec * f;\n"   // the highlight layer: the specular term alone
    "            if (u_amode.y == 2) {\n"   // the fighter shader: F = F0 + (max(F0, 1 - r) - F0) (1 - N.V)^5, F0 = 0.2 PRM a; colour = mix(diffuse + highlight, cube x AO, F)
    "                vec3 f0g = mix(vec3(0.2 * g_sp), alb, g_metal);\n"
    "                vec3 fg = f0g + (max(vec3(1.0 - g_rough), f0g) - f0g) * pow(1.0 - nv, 5.0);\n"
    "                vec3 lin = pow(max(c.rgb, vec3(0.0)), vec3(2.2)) + (((int(u_sss2.z) & 4) != 0 ? vec3(0.0) : g_spec * fg) + g_sssadd) * c.a;\n"
    "                c.rgb = pow(mix(lin, g_env, (int(u_sss2.z) & 2) != 0 ? vec3(0.0) : fg * c.a), vec3(1.0 / 2.2));\n"
    "            } else if (u_amode.y != 0) c.rgb = pow(pow(max(c.rgb, vec3(0.0)), vec3(2.2)) + (g_spec * f + g_sssadd) * c.a, vec3(1.0 / 2.2));\n"
    "            else c.rgb += g_spec * f * c.a;\n"
    "            vec3 upv = normalize(mat3(u_view) * vec3(0.0, 1.0, 0.0));\n"
    "            vec4 lr = u_lon != 0 ? vec4(u_lkr, u_lkl.y) : vec4(1.0);\n"   // the look's rim colour and strength
    "            if (u_amode.x == 1) {\n"   // Smash 4: the fresnel hemisphere x the material's colour x (1 - N.V)^(1 + param)
    "                if (u_fres.y > 0.5) c.rgb += u_rim.rgb * lr.rgb * lr.a * mix(u_fgnd, u_fsky, dot(g_n, upv) * 0.5 + 0.5) * pow(1.0 - nv, 1.0 + u_fres.x) * c.a;\n"
    "            } else if (u_amode.x == 2) {\n"   // Ultimate (ssbh_wgpu GetRimBlend): toward rim x scene rim x ambient
    "                float rb = clamp(pow(1.0 - nv, 5.0) * u_srim.a * u_rim.a * lr.a * g_knl, 0.0, 1.0);\n"
    "                vec3 rc = pow(clamp(u_rim.rgb * lr.rgb * u_srim.rgb * g_famb, 0.0, 1.0), vec3(1.0 / 2.2));\n"
    "                c.rgb = mix(c.rgb, rc, rb * c.a);\n"
    "            } else {\n"
    "                c.rgb += u_rim.rgb * lr.rgb * u_rim.a * lr.a * pow(1.0 - nv, 3.0) * c.a;\n"
    "            }\n"
    "            if (u_glut != 0) {\n"   // the look: a gain before the LUT, its strength
    "                if (u_lon != 0) c.rgb *= u_lku.x;\n"
    "                vec3 cg = clamp(c.rgb, 0.0, 1.0);\n"
    // the game's tone map (claim ult.post.scene-ceiling; MeshView.game_light): the scene holds half the colour (UNORM, so at most 2 in
    // linear light), encoded (x 2^(-1/2.2) = 0.7297 here), graded, x 1.3703
    "                if (u_amode.y == 2) {\n"
    "                    cg = clamp(c.rgb * 0.7297, 0.0, 1.0);\n"
    "                    c.rgb = mix(cg, texture(u_lut, cg * (15.0 / 16.0) + 1.0 / 32.0).rgb, u_lon != 0 ? 0.99961 * u_lku.y : 0.99961) * 1.3703;\n"
    "                } else {\n"
    "                vec3 hx = u_glut == 2 ? max(c.rgb - cg, vec3(0.0)) : vec3(0.0);\n"   // an HDR scene: what is above 1 passes the grading(the stage programs scale encoded colour; their linear gains are converted when the material is built)
    "                c.rgb = mix(c.rgb, texture(u_lut, cg * (15.0 / 16.0) + 1.0 / 32.0).rgb, u_lon != 0 ? 0.99961 * u_lku.y : 0.99961) + hx;\n"
    "                }\n"
    "            }\n"
    "        }\n"
    "    } else {\n"
    "        vec4 t0 = (u_has_tex & 1) != 0 ? texture(u_tex0, v_uv0) : vec4(1.0);\n"
    "        if ((u_rc & 1) != 0) t0.rgb = recolor(t0.rgb, 0, v_uv0), g_rid = g_lr;\n"   // tile 0's texels (SSB64's), tile 1's
    "        vec4 t1 = (u_has_tex & 2) != 0 ? texture(u_tex1, v_uv1) : t0;\n"
    "        if ((u_rc & 2) != 0 && (u_has_tex & 2) != 0) t1.rgb = recolor(t1.rgb, 1, v_uv1);\n"
    "        c = cycle(u_cc0c, u_cc0a, vec4(0.0), t0, t1, v_shade);\n"
    "        if ((u_flags & 256) != 0) c = cycle(u_cc1c, u_cc1a, c, t0, t1, v_shade);\n"
    "    }\n"
    // the overlay (mesh_set_overlay: Melee's ColAnim TEV stages after the material's, ftmaterial.c)
    "    if (u_cap == 0 && (u_ovc.a > 0.0 || u_ova.w > 0.0) && u_ovm.w > 0.5) {\n"   // (linear: Ultimate's colour blend, in linear light, the add on the rim)
    "        vec3 l = pow(max(c.rgb, vec3(0.0)), vec3(2.2));\n"
    "        float rimf = pow(1.0 - abs(dot(normalize(v_en), normalize(-v_eye))), u_ovm.w);\n"
    "        l = mix(l * (1.0 + u_ovm.rgb) + u_ova.rgb * rimf, u_ovc.rgb, u_ovc.a);\n"
    "        c.rgb = pow(max(l, vec3(0.0)), vec3(1.0 / 2.2));\n"
    "    } else if (u_cap == 0 && (u_ovc.a > 0.0 || u_ova.w > 0.0)) {\n"
    "        float ndl = max(dot(normalize(v_en), u_ovd), 0.0);\n"
    "        c.rgb = c.rgb * (1.0 + u_ovm.rgb * ndl) + u_ova.rgb * ndl;\n"
    "        c.rgb = mix(c.rgb, u_ovc.rgb, u_ovc.a);\n"
    "    }\n"
    // the ink on a fighter (mesh_set_overlay ink): blobs of a noise fixed to the model, the noise's level that leaves u_ovi.a of it above
    "    if (u_cap == 0 && u_ovi.a > 0.0) {\n"
    "        vec3 q = v_opos * 1.0;\n"
    "        float n = 0.65 * ink_n(q) + 0.35 * ink_n(q * 2.3 + 7.1);\n"
    // (the share's curve: half of the body at 100 ink, two thirds at 120 as before; from two thirds the level falls to below the noise's least, so that from 180
    // ink, the share 1, the whole body is covered, as Fox at 300 in the game's frames of sp_inkling_ink_empty 905 .. 1090. The old curve stopped at 0.39 and left
    // a fifth of him bare: the playtest of 2026-12-21, inkling-fox 3. Claim ult.inkling.ink-look)
    "        float t = u_ovi.a <= 0.667 ? 0.53 + 0.28 * (0.5 - u_ovi.a) : mix(0.4833, -0.02, (u_ovi.a - 0.667) / 0.333);\n"
    "        float k = smoothstep(t - 0.015, t + 0.015, n) * min(u_ovi.a * 8.0, 1.0);\n"
    "        vec3 en = normalize(v_en);\n"
    "        float ndl = max(dot(en, normalize(vec3(-0.3, 0.6, 0.75))), 0.0);\n"
    "        float sp = pow(max(dot(en, normalize(vec3(-0.15, 0.35, 1.0))), 0.0), 16.0);\n"
    "        c.rgb = mix(c.rgb, u_ovi.rgb * (0.5 + 0.6 * ndl) + vec3(0.15 * sp), k);\n"
    "    }\n"
    "    if ((u_flags & 64) != 0 && c.a < u_alpha_ref) discard;\n"
    "    if (u_fog.x == 16) {\n"   // Smash 4's material fog (claim sm4sh.stage.fog): the eye distance's smoothstep, clamped to [min, max]
    "        if ((u_flags & 4096) != 0 && u_s4f.w > 0.0) {\n"
    "            float t = clamp((length(v_eye) - u_s4f.x) / max(u_s4f.y - u_s4f.x, 1e-6), 0.0, 1.0);\n"
    "            c.rgb = mix(c.rgb, u_fogc, min(u_s4f.w, max(u_s4f.z, t * t * (3.0 - 2.0 * t))));\n"
    "        }\n"
    "    } else if ((u_fog.x & 8) != 0 && (u_flags & 4096) != 0) {\n"   // Ultimate's scene fog (claim ult.shader.scene-fog): the vertex shader's distance term, per pixel
    "        float dc = clamp(-v_eye.z, u_ufog.x, u_ufog.y);\n"
    "        float f = clamp((u_ufog.x - dc) * (0.5 + u_ufog.z) / (-dc + (0.5 + u_ufog.z) * u_ufog.x + (0.5 - u_ufog.z) * u_ufog.y), 0.0, 1.0) * abs(u_ufog.w);\n"
    "        vec3 fc = u_fogc;\n"
    "        if (u_skyc.w > 0.5) fc += pow(clamp(dot(normalize(-(v_eye * mat3(u_view))), u_skys.xyz), 0.0, 1.0), u_skys.w) * u_skyc.rgb;\n"
    "        c.rgb = pow(mix(pow(max(c.rgb, vec3(0.0)), vec3(2.2)), fc, f), vec3(1.0 / 2.2));\n"
    "        if (u_ufog.w < 0.0) c.rgb = vec3(f * 10.0);\n"
    "    } else if (u_fog.x != 0 && (u_flags & 4096) != 0) {\n"   // RM_FOG
    "        float z = u_fog.y != 0 ? length(v_eye.xz) : -v_eye.z;\n"
    "        float f = clamp((z - u_fogp.x) / max(u_fogp.y - u_fogp.x, 1e-6), 0.0, 1.0);\n"
    "        int t = u_fog.x & 7;\n"
    "        if (t == 4) f = 1.0 - exp2(-8.0 * f);\n"
    "        else if (t == 5) f = 1.0 - exp2(-8.0 * f * f);\n"
    "        else if (t == 6) f = exp2(-8.0 * (1.0 - f));\n"
    "        else if (t == 7) f = exp2(-8.0 * (1.0 - f) * (1.0 - f));\n"
    "        c.rgb = mix(c.rgb, u_fogc, f);\n"
    "    }\n"
    "    if (u_cap != 0) {\n"   // mesh_set_capture's layers (a float target)
    "        if (v_win < 0.02) discard;\n"   // (a wire-in piece not yet in)
    "        if (u_capo == 2 && u_cap < 8) {\n"   // an additive draw (mesh_draw_additive): no surface in the data layers; in the albedo,
    "            if (u_cap != 1) discard;\n"      // its coverage its brightness (the colour scaled to keep what the blend adds)
    "            float m = min(max(max(c.r, c.g), c.b) * c.a, 1.0);\n"
    "            if (m < 1e-3) discard;\n"
    "            c = vec4(c.rgb * (c.a / m), m);\n"
    "        } else if (u_capo == 1) c.a = 1.0;\n"
    "        if (u_cap == 1) { o_col = c; return; }\n"
    "        if (u_cap >= 8) {\n"   // the WIRE layers: r the triangle edges' coverage (u_freg / 16 pixels wide, faded where the triangles shrink to a few pixels), g 1 on a surface
    "            if (c.a < 0.5) discard;\n"
    "            float dpx = 1e6, hmax = 0.0;\n"
    "            for (int k = 0; k < 3; k++) {\n"
    "                float bk = v_bary[k];\n"
    "                float gl = max(length(vec2(dFdx(bk), SM_DFDY(bk))), 1e-6);\n"
    "                dpx = min(dpx, bk / gl);\n"
    "                hmax = max(hmax, 1.0 / gl);\n"
    "            }\n"
    "            float wtu = (-v_eye.z - u_wd0.x) * u_wd0.y;\n"                      // the depth falloff: 0 at the near mark, 1 at the far
    "            if (wtu < -3.0) wtu = 1e3;\n"                                     // (a backdrop image drawn at the near plane is the far end)
    "            float wt = clamp(wtu, 0.0, 1.0);\n"
    "            float bgm = smoothstep(u_wd2.x, min(u_wd2.x + 0.3, 1.0), wt);\n"    // the backdrop's share past the stage
    // the reveal: the lines show where the depth (the falloff's scale) is behind / ahead of the front u_wd2.w, a soft band u_wd2.y wide
    // (positive: the front sweeps near to far and the near side is shown; negative: far to near; 0: no reveal)
    "            float rv = u_wd2.y > 0.0 ? 1.0 - smoothstep(u_wd2.w - u_wd2.y, u_wd2.w, wtu) : (u_wd2.y < 0.0 ? smoothstep(u_wd2.w, u_wd2.w - u_wd2.y, wtu) : 1.0);\n"
    "            bool fgt = u_wd2.z > 0.5;\n"
    "            float lw = mix(1.0, u_wd0.z, wt) * (fgt ? 1.0 : mix(u_wd1.x, u_wd1.z, bgm));\n"
    "            float la = mix(1.0, u_wd0.w, wt) * (fgt ? 1.0 : mix(u_wd1.y, u_wd1.w, bgm)) * rv;\n"
    "            float wpx = max(float(u_freg), 4.0) / 16.0 * lw;\n"
    "            float cov = (1.0 - smoothstep(wpx * 0.5 - 0.5, wpx * 0.5 + 0.5, dpx)) * clamp((hmax - 3.0) / 5.0, 0.0, 1.0) * la * clamp(lw * 2.0, 0.0, 1.0);\n"
    "            if (u_wtr[0].w > 0.0) {\n"   // (the traced lines instead of the edges; a shed piece's own edges at a share)
    "                float ec = v_shl > 0.0 ? cov * u_wtr[2].w : 0.0;\n"
    "                cov = max(wtr_cov(v_opos, v_anc.xyz, wpx) * la * clamp(lw * 2.0, 0.0, 1.0), ec);\n"
    "            }\n"
    "            if (v_shl > 0.0 && hmax > v_shl) discard;\n"   // (a shed piece longer than the limit: a long sliver reads as a line off the fighter, not a piece)
    "            if (u_cap == 9 && cov < 0.01) discard;\n"   // (the x-ray layer: the lines alone)
    "            o_col = vec4(cov * v_win, 1.0, 0.0, fgt ? 1.0 : 0.5);\n"   // (a: the layer, 1 a fighter)
    "            return;\n"
    "        }\n"
    "        if (c.a < 0.5) discard;\n"
    "        if (u_freg != 0) g_rid = u_freg;\n"
    "        vec3 n;\n"
    "        if ((u_flags & 65536) != 0) n = g_n;\n"
    "        else if ((u_flags & (16384 | 1)) != 0) n = normalize(v_en) * (gl_FrontFacing ? 1.0 : -1.0);\n"
    "        else n = normalize(cross(dFdx(v_eye), SM_DFDY(v_eye)));\n"   // no normal: the face's
    "        if (u_cap == 2) o_col = vec4(n, 1.0);\n"
    "        else if (u_cap == 3 || u_cap == 6) o_col = vec4(v_eye, 1.0);\n"
    "        else if (u_cap == 4) o_col = vec4(float(g_rid), 0.0, 0.0, 1.0);\n"
    "        else if (u_cap == 7) o_col = vec4(v_slot, float(u_freg), 0.0, 1.0);\n"   // the bone layer: the slot and the caller's tag
    "        else o_col = vec4((u_flags & 65536) != 0 ? g_spec : (u_flags & 16384) != 0 ? g_hl : v_ras1.rgb, 1.0);\n"
    "        return;\n"
    "    }\n"
    // the overlay's hue rotation (mesh_set_overlay hue): the OKLab chroma plane turned, its chroma raised and the hue's own colour washed in
    "    if (u_cap == 0 && u_ovh.y > 0.0) c.rgb = ov_hue(c.rgb, u_ovh.x, u_ovh.y);\n"
    "    if (u_lon != 0) c.rgb = lk_grade(c.rgb);\n"   // the look's grade (mesh_set_look)
    "    o_col = c * u_tint;\n"
    "}\n"
    "#endif\n";

static const char *kImgGLSL =
    "#ifdef VERTEX\n"
    "layout(location = 0) in vec2 a_pos;\n"
    "layout(location = 1) in vec2 a_uv;\n"
    "out vec2 v_uv;\n"
    "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); v_uv = a_uv; }\n"
    "#endif\n"
    "#ifdef FRAGMENT\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec4 u_tint;\n"
    "out vec4 o_col;\n"
    "void main() { o_col = texture(u_tex, v_uv) * u_tint; }\n"
    "#endif\n";

const char *mesh_glsl_src(void) { return kGLSL; }

// A linked program's uniform locations, its samplers' units set once (they never change).
static void prog_locate(MeshProg *p, GLuint restore)
{
#define MESH_ULOC_GET(n) p->u_##n = glGetUniformLocation(p->id, "u_" #n);
    MESH_ULOCS(MESH_ULOC_GET)
#undef MESH_ULOC_GET
    for (int k = 0; k < RM_MAPS; k++) {
        char nm[16];
        snprintf(nm, sizeof nm, "u_tex%d", k);
        p->u_tex[k] = glGetUniformLocation(p->id, nm);
        snprintf(nm, sizeof nm, "u_rmap%d", k);
        p->u_rmap[k] = glGetUniformLocation(p->id, nm);
    }
    glUseProgram(p->id);
    glUniform1i(p->u_bones, BONE_UNIT);
    glUniform1i(p->u_wanc, BONE_UNIT);   // (the wire-in: the GPU backend's alone; inert here, u_win stays 0)
    glUniform1i(p->u_sanc, BONE_UNIT);   // (the shed's LIMB mode, likewise: u_shd is zeroed for it)
    glUniform1i(p->u_wtrd, BONE_UNIT);   // (the traced lines, likewise: u_wtr stays 0)
    for (int k = 0; k < RM_MAPS; k++) glUniform1i(p->u_tex[k], k), glUniform1i(p->u_rmap[k], kRmapUnit[k]);
    glUniform1i(p->u_ntex, RM_MAPS);
    glUniform1i(p->u_ptex, RM_MAPS + 1);
    glUniform1i(p->u_rtab, RTAB_UNIT);
    glUniform1i(p->u_lut, LUT_UNIT);
    glUniform1i(p->u_ibl, IBL_UNIT);
    glUniform1i(p->u_shadow, SHADOW_UNIT);
    glUseProgram(restore);
    p->view_gen = 0;
}

// --- specialised programs ---
// The shared program reads each material's structure from uniforms: a TEV stage's inputs pick among a dozen
// sources at run time and index the earlier stages' results dynamically, and its alpha test's discard is in
// every draw's code. Per pixel that is several times the arithmetic of the material itself (and a discard
// anywhere keeps a tile-based GPU from culling hidden opaque pixels). A specialised program is the same
// source with the structure as constants: the compiler folds the selectors away and drops what the
// material doesn't use. Same arithmetic, so the same picture.

void mesh_prog_key(ProgKey *k, const RmDraw *d, int has, int rc)
{
    memset(k, 0, sizeof *k);
    k->flags = d->flags & MESH_SPEC_FLAGS;
    k->has = (u8)has;
    k->rc = (u8)rc;
    if (d->flags & RM_STAGED) {
        k->chan = d->chan;
        u32 n = d->nstages > RM_STAGES ? RM_STAGES : d->nstages;
        k->nst = (u8)n;
        for (int m = 0; m < RM_MAPS; m++) k->texgen[m] = d->texgen[m];
        for (u32 s = 0; s < n; s++) {
            const RmStage *st = &d->stage[s];
            memcpy(k->st[s].cin, st->cin, 4);
            memcpy(k->st[s].ain, st->ain, 4);
            k->st[s].cop = (u8)(st->cop | (st->cbias << 2) | (st->cscale << 4) | (st->cclamp ? 64 : 0));
            k->st[s].aop = (u8)(st->aop | (st->abias << 2) | (st->ascale << 4) | (st->aclamp ? 64 : 0));
            k->st[s].map = st->map;
            k->st[s].tswap = st->tswap;
        }
        if (d->flags & (RM_PIXEL | RM_WATER)) {
            k->pmap[0] = (s8)(d->nrm_tex >= 0 ? d->nrm_uv : -1);
            k->pmap[1] = (s8)(d->prm_tex >= 0 ? d->prm_uv : -1);
        }
    } else {
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < 4; i++) k->cc[c * 8 + i] = d->cc[c].c[i], k->cc[c * 8 + 4 + i] = d->cc[c].a[i];
    }
}

u64 mesh_prog_hash(const ProgKey *k)
{
    const u8 *b = (const u8 *)k;
    u64 h = 1469598103934665603ull;
    for (size_t i = 0; i < sizeof *k; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// The specialised programs' header: the key's constants and the stage macro (both backends put it before kGLSL).
char *mesh_spec_header(const ProgKey *k)
{
    char *src = malloc(16384);
    if (!src) return NULL;
    size_t o = 0, cap = 16384;
#define P(...) o += (size_t)snprintf(src + o, cap - o, __VA_ARGS__)
    P("#define SPEC 1\n");
    P("const int u_flags = %d;\nconst int u_chan = %d;\nconst int u_has_tex = %d;\nconst int u_nst = %d;\nconst int u_rc = %d;\n",
      (int)k->flags, (int)k->chan, (int)k->has, (int)k->nst, (int)k->rc);
    P("const ivec4 u_texgen = ivec4(%d, %d, %d, %d);\n", k->texgen[0], k->texgen[1], k->texgen[2], k->texgen[3]);
    P("const ivec2 u_pmap = ivec2(%d, %d);\n", k->pmap[0], k->pmap[1]);
    const char *ccn[4] = { "u_cc0c", "u_cc0a", "u_cc1c", "u_cc1a" };
    for (int i = 0; i < 4; i++)
        P("const ivec4 %s = ivec4(%d, %d, %d, %d);\n", ccn[i], k->cc[i * 4], k->cc[i * 4 + 1], k->cc[i * 4 + 2], k->cc[i * 4 + 3]);
    const char *an[3] = { "u_sc", "u_sa", "u_so" };
    for (int a = 0; a < 3; a++) {
        P("const ivec4 %s[12] = ivec4[12](", an[a]);
        for (int s = 0; s < RM_STAGES; s++) {
            const u8 *v = a == 0 ? k->st[s].cin : k->st[s].ain;
            if (a < 2) P("ivec4(%d, %d, %d, %d)%s", v[0], v[1], v[2], v[3], s + 1 < RM_STAGES ? ", " : "");
            else P("ivec4(%d, %d, %d, %d)%s", k->st[s].cop, k->st[s].aop, k->st[s].map, k->st[s].tswap, s + 1 < RM_STAGES ? ", " : "");
        }
        P(");\n");
    }
    // the stage loop's body once per stage, its index a literal
    P("#define SPEC_STAGES");
    for (int s = 0; s < k->nst; s++)
        P(" { ivec4 so = u_so[%d]; vec4 tx = so.z == 0 ? T[0] : so.z == 1 ? T[1] : so.z == 2 ? T[2] : so.z == 3 ? T[3] : vec4(1.0);"
          " if (so.w != 0) tx = tev_swap(tx, so.w);"
          " vec4 k = u_sk[%d]; ivec4 ci = u_sc[%d], ai = u_sa[%d];"
          " vec3 ca = sin_c(ci.x, tx, k), cb = sin_c(ci.y, tx, k), cc = sin_c(ci.z, tx, k);"
          " vec3 l = mix(ca, cb, cc); vec3 d = sin_c(ci.w, tx, k);"
          " vec3 c = (((so.x & 3) == 2 ? stage_add_lin(ca, cb, cc, d) : (so.x & 3) == 1 ? d - l : d + l) + tev_bias(so.x)) * tev_scale(so.x);"
          " if ((so.x & 64) != 0) c = u_glut == 2 ? max(c, vec3(0.0)) : clamp(c, 0.0, 1.0);"
          " float la = mix(sin_a(ai.x, tx, k), sin_a(ai.y, tx, k), sin_a(ai.z, tx, k)); float da = sin_a(ai.w, tx, k);"
          " float a = (((so.y & 3) == 1 ? da - la : da + la) + tev_bias(so.y)) * tev_scale(so.y);"
          " if ((so.y & 64) != 0) a = clamp(a, 0.0, 1.0); R[%d] = vec4(c, a); last = R[%d]; }",
          s, s, s, s, s, s);
    P("\n");
#undef P
    src[o] = 0;
    return src;
}

// $SM_MESH_DUMP=<folder>: each specialised program's stages as the driver gets them, fs_<key hash>.frag
// (and the shared vertex stage, mesh.vert), for offline checks (tools/dev/glsl_index_check.py).
static void prog_dump(const ProgKey *k, const char *src)
{
    const char *dir = getenv("SM_MESH_DUMP");
    if (!dir || !*dir) return;
    char path[1024];
    for (int vs = 0; vs < 2; vs++) {
        if (vs) snprintf(path, sizeof path, "%s/mesh.vert", dir);
        else snprintf(path, sizeof path, "%s/fs_%016llx.frag", dir, (unsigned long long)mesh_prog_hash(k));
        FILE *f = fopen(path, "wb");
        if (!f) {
            SDL_Log("mesh: SM_MESH_DUMP: can't write %s", path);
            return;
        }
        fprintf(f, "%s%s%s", GFX_GLSL_PRELUDE, vs ? "#define VERTEX 1\n" : "#define FRAGMENT 1\n", vs ? kGLSL : src);
        fclose(f);
    }
}

// A key's fragment source (the specialised header + the body): malloc'd.
static char *prog_source(const ProgKey *k)
{
    char *hdr = mesh_spec_header(k);
    if (!hdr) return NULL;
    char *src = malloc(strlen(hdr) + strlen(kGLSL) + 1);
    if (!src) return free(hdr), NULL;
    size_t o = strlen(hdr);
    memcpy(src, hdr, o);
    free(hdr);
    memcpy(src + o, kGLSL, strlen(kGLSL) + 1);
    prog_dump(k, src);
    return src;
}

static MeshProg *prog_wrap(GLuint id, GLuint restore)
{
    if (!id) return NULL;
    MeshProg *p = calloc(1, sizeof *p);
    p->id = id;
    prog_locate(p, restore);
    return p;
}

// Build a key's program on this thread (no compile thread: glcompile.h; its binary still kept); `restore` the program bound afterwards
// (prog_locate binds it to set its samplers).
static MeshProg *prog_compile(const ProgKey *k, GLuint restore)
{
    char *src = prog_source(k);
    if (!src) return NULL;
    bool hit = false;
    GLuint id = glc_link_now(s_m.vs, kGLSL, src, "mesh (specialised)", NULL, 0, &hit);
    free(src);
    if (hit) s_m.nhit++;
    return prog_wrap(id, restore);
}

// The table slot of a key: its own, or the empty one it would take (NULL when full).
static ProgSlot *prog_slot(const ProgKey *k, u64 h)
{
    if (!s_m.slot) s_m.slot = calloc(PROG_SLOTS, sizeof *s_m.slot);
    if (!s_m.slot) return NULL;
    for (u32 i = 0; i < PROG_SLOTS; i++) {
        u32 j = (u32)(h + i) & (PROG_SLOTS - 1);
        if (!s_m.slot[j].used || (s_m.slot[j].hash == h && !memcmp(&s_m.slot[j].key, k, sizeof *k))) return &s_m.slot[j];
    }
    return NULL;
}

// Building a program takes several ms (on macOS about 6, its fragment stage and the link: the vertex stage is
// shared), all on the calling thread: a compile thread with a shared context doesn't help there, the driver
// holds the share group's lock for the whole build and the main thread's next texture bind waits on it. So
// they're built here, at most one a 16 ms window while a match is drawn (MESH_COMPILE_NS: a frame keeps
// its time), and a model's are queued when it's uploaded so a loading screen builds them (mesh_programs_pump).
// The window opens again 16 ms after the compiling in it ended, not 16 ms after it opened: a driver that takes 200-900 ms
// a program (an AMD FireGL 19.30 PC, 2026-12-23) otherwise found the window over by the next draw of the same frame and
// built one program per draw, 1-2 s frames.
static bool prog_budget(void)
{
    u64 now = SDL_GetTicksNS();
    if (now - s_m.window_ns > 16000000ull + s_m.spent_ns) s_m.window_ns = now, s_m.spent_ns = 0;
    return s_m.spent_ns < MESH_COMPILE_NS;
}

static void prog_build(ProgSlot *sl)
{
    if (glc_threaded()) {   // (on the compile thread: polled by prog_poll)
        if (sl->job) return;
        char *src = prog_source(&sl->key);
        sl->job = src ? glc_submit(s_m.vs, kGLSL, src, "mesh (specialised)", NULL, 0, true, true) : NULL;
        free(src);
        if (sl->job) {
            if (s_m.nfly == s_m.cfly) s_m.cfly = s_m.cfly ? s_m.cfly * 2 : 64, s_m.fly = realloc(s_m.fly, sizeof *s_m.fly * s_m.cfly);
            s_m.fly[s_m.nfly++] = (u32)(sl - s_m.slot);
            return;
        }
    }
    u64 t0 = SDL_GetTicksNS();
    MeshProg *p = prog_compile(&sl->key, s_m.cur ? s_m.cur->id : 0);
    u64 dt = SDL_GetTicksNS() - t0;
    s_m.spent_ns += dt;
    s_m.compile_ns_total += dt;
    sl->p = p, sl->pending = false;   // (a failed compile stays NULL: the shared program)
    s_m.npending--;
    if (p) s_m.nprogs++;
    else s_m.nfail++;
}

// The compile thread's finished programs into their slots (main thread: their uniforms located here).
static void prog_poll(void)
{
    for (u32 i = 0; i < s_m.nfly;) {
        ProgSlot *sl = &s_m.slot[s_m.fly[i]];
        GLuint id = 0;
        f64 ms = 0.0;
        bool hit = false;
        int r = glc_poll(sl->job, &id, &ms, &hit);
        if (r == 0) {
            i++;
            continue;
        }
        sl->job = NULL;
        sl->p = r > 0 ? prog_wrap(id, s_m.cur ? s_m.cur->id : 0) : NULL;
        sl->pending = false;
        s_m.npending--;
        s_m.compile_ns_total += (u64)(ms * 1e6);
        if (hit) s_m.nhit++;
        if (sl->p) s_m.nprogs++;
        else s_m.nfail++;
        s_m.fly[i] = s_m.fly[--s_m.nfly];
    }
}

static bool spec_on(void)
{
    if (s_m.spec < 0) {
        const char *e = getenv("SM_MESH_UBER");
        s_m.spec = e && *e && strcmp(e, "0") ? 0 : 1;
    }
    return s_m.spec == 1;
}

// A key's slot, taken (pending its build) if it's new; NULL when the table is full.
static ProgSlot *prog_want(const ProgKey *k)
{
    u64 h = mesh_prog_hash(k);
    ProgSlot *sl = prog_slot(k, h);
    if (sl && !sl->used) {
        sl->key = *k, sl->hash = h, sl->used = true, sl->pending = true;
        s_m.npending++;
    }
    return sl;
}

// The program for a draw: its specialised one, else the shared one until that is built.
static MeshProg *prog_for(const RmDraw *d, int has, int rc)
{
    if (!spec_on()) return &s_m.uber;
    ProgKey k;
    mesh_prog_key(&k, d, has, rc);
    ProgSlot *sl = prog_want(&k);
    if (!sl) return &s_m.uber;
    if (sl->pending && !sl->job && glc_threaded()) prog_build(sl);   // (off this thread: nothing to budget)
    else if (sl->pending && !sl->job && prog_budget()) {
        // Deferred (a match): a material drawn with the shared program still gets its own, one at a time. A model that
        // arrives mid-match (a ROM-less client's stage, after its load wait gave up) would otherwise draw shared for the
        // whole match, several times slower on a weak GPU; one build is a frame's worth of time every quarter second.
        u64 now = SDL_GetTicksNS();
        if (!s_m.defer) prog_build(sl);
        else if (now - s_m.trickle_ns >= MESH_TRICKLE_NS) s_m.trickle_ns = now, prog_build(sl);
    }
    return sl->p ? sl->p : &s_m.uber;
}

// The maps a draw samples (prog_for's `has`): RM_STAGED's four, the N64 combiner's two.
int mesh_draw_has(const RmDraw *d)
{
    int nmaps = (d->flags & RM_STAGED) ? RM_MAPS : 2, has = 0;
    for (int m = 0; m < nmaps; m++)
        if (d->tex[m] >= 0) has |= 1 << m;
    return has;
}

void mesh_programs_pump(f64 budget_ms)
{
    GPU_FWDV(mesh_gpu_programs_pump(budget_ms));
    prog_poll();
    if (!s_m.npending || !s_m.slot) return;
    u64 t0 = SDL_GetTicksNS(), lim = (u64)(budget_ms * 1e6);
    if (glc_threaded()) {   // every pending one queued on the compile thread; a long budget (a screenshot, a bench) waits for them, bounded
        for (u32 i = 0; i < PROG_SLOTS; i++)
            if (s_m.slot[i].used && s_m.slot[i].pending && !s_m.slot[i].job) prog_build(&s_m.slot[i]);
        while (budget_ms >= 100.0 && s_m.nfly && SDL_GetTicksNS() - t0 < (lim < 120000000000ull ? lim : 120000000000ull)) {
            SDL_Delay(1);
            prog_poll();
        }
        return;
    }
    for (u32 i = 0; i < PROG_SLOTS && s_m.npending; i++) {
        if (!s_m.slot[i].used || !s_m.slot[i].pending) continue;
        if (budget_ms > 0.0 ? SDL_GetTicksNS() - t0 >= lim : !prog_budget()) break;
        prog_build(&s_m.slot[i]);
    }
}

u32 mesh_programs_pending(void)
{
    GPU_FWD(mesh_gpu_programs_pending());
    prog_poll();
    return s_m.npending;
}

void mesh_programs_defer(bool on) { s_m.defer = on; }   // (the gpu backend builds off the main thread: nothing to defer)

static void observe(const RmModel *m);
static void gl_programs_want(const RmModel *m);
void mesh_programs_want(const RmModel *m)
{
    observe(m);
    GPU_FWDV(mesh_gpu_programs_want(m));
    gl_programs_want(m);
}

static void gl_programs_want(const RmModel *m)
{
    for (u32 i = 0; m && i < m->nd && spec_on(); i++) {
        ProgKey k;
        mesh_prog_key(&k, &m->d[i], mesh_draw_has(&m->d[i]), 0);
        prog_want(&k);
    }
}

void mesh_programs_want_target(const RmModel *m)
{
    GPU_FWDV(mesh_gpu_programs_want_target(m));
    (void)m;
}

// ---- records, the observer, warming ahead (mesh.h "programs ahead of their models") ----

void mesh_progrec_make(ProgRec *r, const RmDraw *d)
{
    memset(r, 0, sizeof *r);
    mesh_prog_key(&r->key, d, mesh_draw_has(d), 0);
    r->dflags = d->flags & MESH_REC_DFLAGS;
    r->bsrc = d->blend_src, r->bdst = d->blend_dst, r->layer2 = d->layer >= 2;
}

void mesh_progrec_draw(const ProgRec *r, RmDraw *d)
{
    memset(d, 0, sizeof *d);
    d->flags = r->dflags | r->key.flags;
    d->blend_src = r->bsrc, d->blend_dst = r->bdst, d->layer = r->layer2 ? 2 : 0;
}

u64 mesh_progrec_key_hash(const MeshProgRec *r) { return mesh_prog_hash(&((const ProgRec *)(const void *)r->b)->key); }

u64 mesh_progrec_hash(const MeshProgRec *r)
{
    u64 h = 1469598103934665603ull;
    for (size_t i = 0; i < sizeof(ProgRec); i++) h = (h ^ r->b[i]) * 1099511628211ull;
    return h;
}

u32 mesh_progrecs(const RmModel *m, MeshProgRec *out, u32 max)
{
    u32 n = 0;
    for (u32 i = 0; m && i < m->nd; i++) {
        if (n < max) {
            memset(&out[n], 0, sizeof out[n]);
            mesh_progrec_make((ProgRec *)(void *)out[n].b, &m->d[i]);
        }
        n++;
    }
    return n;
}

static MeshProgObserver s_obs;
static void *s_obs_user;
static u32 s_obs_tag;
void mesh_programs_observe(MeshProgObserver fn, void *user) { s_obs = fn, s_obs_user = user; }
u32 mesh_programs_tag(u32 tag)
{
    u32 o = s_obs_tag;
    s_obs_tag = tag;
    return o;
}

u64 mesh_programs_identity(void)
{
    u64 h = sm_cache_mix_str(MESH_PROGREC_VERSION, kGLSL);
    GPU_FWD(sm_cache_mix(h, mesh_gpu_identity()));
    return sm_cache_mix(sm_cache_mix_str(h, glc_driver_string()), GLC_VERSION | ((u64)glc_threaded() << 32));
}

MeshWarm *mesh_programs_warm(const MeshProgRec *recs, u32 n)
{
    GPU_FWD(mesh_gpu_warm(recs, n));
    // (no thread: a warm-ahead would compile on the main thread; nothing kept, as Apple's GL keeps nothing: wasted work)
    if (!n || !spec_on() || !glc_threaded() || !glc_keeps_builds()) return NULL;
    char *src = prog_source(&((const ProgRec *)(const void *)recs[0].b)->key);
    GlcJob *j = src ? glc_submit(s_m.vs, kGLSL, src, "mesh (ahead)", NULL, 0, false, false) : NULL;
    free(src);
    return (MeshWarm *)(void *)j;   // (GL: the job itself; the states need nothing)
}

int mesh_programs_warm_poll(MeshWarm *w, f64 *ms)
{
    GPU_FWD(mesh_gpu_warm_poll(w, ms));
    return w ? glc_poll((GlcJob *)(void *)w, NULL, ms, NULL) : -1;
}

u32 mesh_programs_warm_pipelines(void)
{
    GPU_FWD(mesh_gpu_warm_pipelines());
    return 0;
}

bool mesh_programs_have(const MeshProgRec *r)
{
    GPU_FWD(mesh_gpu_have(r));
    const ProgKey *k = &((const ProgRec *)(const void *)r->b)->key;
    const u64 h = mesh_prog_hash(k);
    for (u32 i = 0; s_m.slot && i < PROG_SLOTS; i++) {
        const ProgSlot *sl = &s_m.slot[(u32)(h + i) & (PROG_SLOTS - 1)];
        if (!sl->used) return false;
        if (sl->hash == h && !memcmp(&sl->key, k, sizeof *k)) return true;
    }
    return false;
}

static void observe(const RmModel *m)
{
    if (!s_obs || !m) return;
    MeshProgRec r;
    for (u32 i = 0; i < m->nd; i++) {
        memset(&r, 0, sizeof r);
        mesh_progrec_make((ProgRec *)(void *)r.b, &m->d[i]);
        s_obs(s_obs_user, s_obs_tag, &r);
    }
}

void mesh_programs_stats(u32 *n, u32 *failed, f64 *compile_ms)
{
    GPU_FWDV(mesh_gpu_programs_stats(n, failed, compile_ms));
    *n = s_m.nprogs;
    *failed = s_m.nfail;
    *compile_ms = (f64)s_m.compile_ns_total * 1e-6;
}

// --- the per-draw tables' textures (TexPool, the frame's cache) ---

static GLuint pool_new_tex(GLsizei w, GLsizei h)
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA, GL_FLOAT, NULL);
    return t;
}

static void pool_init(TexPool *p, GLsizei w, GLsizei h)
{
    memset(p, 0, sizeof *p);
    p->w = w, p->h = h;
    u32 bytes = (u32)w * (u32)h * 16u;
    p->max = POOL_BYTES / bytes;
    if (p->max < 4 * MESH_FRAMES_IN_FLIGHT) p->max = 4 * MESH_FRAMES_IN_FLIGHT;
}

static void pool_free(TexPool *p)
{
    if (p->n) glDeleteTextures((GLsizei)p->n, p->tex);
    free(p->tex);
    free(p->epoch);
    memset(p, 0, sizeof *p);
}

static void tcache_clear(void)
{
    if (s_m.tcache_n) memset(s_m.tcache, 0, sizeof *s_m.tcache * TCACHE_SLOTS);
    s_m.tcache_n = 0, s_m.arena_used = 0;
}

// A texture of the pool to write this frame (bound to the active unit): the oldest, if its frame is
// MESH_FRAMES_IN_FLIGHT behind; else a new one; at the pool's limit the oldest anyway (the driver may wait, and the
// frame's cache forgets what it held).
static GLuint pool_take(TexPool *p)
{
    u32 i = p->next;
    if (!p->n || s_m.epoch - p->epoch[i] < MESH_FRAMES_IN_FLIGHT) {
        if (p->n < p->max) {
            if (p->n == p->cap) {
                u32 cap = p->cap ? p->cap * 2 : 16;
                GLuint *t = realloc(p->tex, sizeof *t * cap);
                u32 *e = t ? realloc(p->epoch, sizeof *e * cap) : NULL;
                if (t) p->tex = t;
                if (e) p->epoch = e, p->cap = cap;
            }
            if (p->n < p->cap) {   // inserted before the oldest
                memmove(&p->tex[i + 1], &p->tex[i], sizeof *p->tex * (p->n - i));
                memmove(&p->epoch[i + 1], &p->epoch[i], sizeof *p->epoch * (p->n - i));
                p->tex[i] = pool_new_tex(p->w, p->h);
                p->n++;
            } else if (!p->n) {
                return s_m.bones_none;   // (out of memory)
            } else {
                tcache_clear();
            }
        } else {
            tcache_clear();
        }
    }
    p->epoch[i] = s_m.epoch;
    p->next = (i + 1) % p->n;
    glBindTexture(GL_TEXTURE_2D, p->tex[i]);
    return p->tex[i];
}

static u64 tcache_hash(const f32 *d, u32 nf, u8 kind)
{
    u64 h = 0xcbf29ce484222325ull ^ ((u64)nf << 8) ^ kind;
    const u8 *b = (const u8 *)d;
    size_t n = (size_t)nf * 4, i = 0;
    for (; i + 8 <= n; i += 8) {
        u64 w;
        memcpy(&w, b + i, 8);
        h = (h ^ w) * 0x100000001b3ull;
        h ^= h >> 32;
    }
    if (i < n) {
        u32 w;
        memcpy(&w, b + i, 4);
        h = (h ^ w) * 0x100000001b3ull;
    }
    return h ^ (h >> 29);
}

// The texture already holding this frame's table (nf floats of `d`), or 0; *slot: where to record it.
static GLuint tcache_find(const f32 *d, u32 nf, u8 kind, u64 h, u32 *slot)
{
    u32 s = (u32)h & (TCACHE_SLOTS - 1);
    for (;; s = (s + 1) & (TCACHE_SLOTS - 1)) {
        const TCacheEntry *e = &s_m.tcache[s];
        if (!e->used) break;
        if (e->hash == h && e->nf == nf && e->kind == kind && !memcmp(s_m.arena + e->off, d, sizeof(f32) * nf)) return e->tex;
    }
    *slot = s;
    return 0;
}

static void tcache_add(u32 slot, const f32 *d, u32 nf, u8 kind, u64 h, GLuint tex)
{
    if (s_m.tcache_n >= TCACHE_MAX || nf > TCACHE_ARENA - s_m.arena_used) return;
    TCacheEntry *e = &s_m.tcache[slot];
    *e = (TCacheEntry){ .hash = h, .nf = nf, .off = s_m.arena_used, .tex = tex, .kind = kind, .used = 1 };
    memcpy(s_m.arena + s_m.arena_used, d, sizeof(f32) * nf);
    s_m.arena_used += nf;
    s_m.tcache_n++;
}

void mesh_frame_end(void)
{
    GPU_FWDV(mesh_gpu_frame_end());
    if (!s_m.uber.id) return;
    s_m.epoch++;
    tcache_clear();
    glFlush();   // (a headless frame has no swap to submit it: the frame's work reaches the GPU in its frame)
}

bool mesh_init(void)
{
    GPU_FWD(mesh_gpu_init());
    if (!gfx_gl_guard("mesh")) return false;
    // the specialised programs' vertex stage: the shared one's (its material uniforms set per draw as they are)
    s_m.vs = gfx_gl_shader(kGLSL, GL_VERTEX_SHADER, "mesh");
    s_m.uber.id = s_m.vs ? glc_link_now(s_m.vs, kGLSL, kGLSL, "mesh", NULL, 0, NULL) : 0;   // (its binary kept too: glcompile.h)
    s_m.img_prog = gfx_gl_program(kImgGLSL, "mesh image");
    if (!s_m.uber.id || !s_m.vs || !s_m.img_prog) return false;
    prog_locate(&s_m.uber, 0);
    s_m.cur = &s_m.uber;
    s_m.spec = -1;
    s_m.ui_tex = glGetUniformLocation(s_m.img_prog, "u_tex");
    s_m.ui_tint = glGetUniformLocation(s_m.img_prog, "u_tint");
    for (int c = 0; c < BONE_CLASSES; c++) pool_init(&s_m.bones_pool[c], 3 * BONE_ROW, 1 << c);
    pool_init(&s_m.rtab_pool, RTAB_W, 1);
    s_m.tcache = calloc(TCACHE_SLOTS, sizeof *s_m.tcache);
    s_m.arena = malloc(sizeof(f32) * TCACHE_ARENA);
    if (!s_m.tcache || !s_m.arena) return false;
    s_m.epoch = MESH_FRAMES_IN_FLIGHT;
    {
        static const f32 zero[3 * BONE_ROW * 4];
        s_m.bones_none = pool_new_tex(3 * BONE_ROW, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3 * BONE_ROW, 1, GL_RGBA, GL_FLOAT, zero);
        s_m.bones_tex = s_m.bones_none;
    }
    glGenTextures(1, &s_m.white);
    glBindTexture(GL_TEXTURE_2D, s_m.white);
    const u8 white[4] = { 255, 255, 255, 255 };
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenVertexArrays(1, &s_m.img_vao);
    glGenBuffers(1, &s_m.img_vbo);
    glBindVertexArray(s_m.img_vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_m.img_vbo);
    glBufferData(GL_ARRAY_BUFFER, 6 * 4 * sizeof(f32), NULL, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(f32), (const void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(f32), (const void *)(2 * sizeof(f32)));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}

void mesh_shutdown(void)
{
    GPU_FWDV(mesh_gpu_shutdown());
    if (!gfx_gl_active) return;
    for (u64 t0 = SDL_GetTicksNS(); s_m.nfly && SDL_GetTicksNS() - t0 < 10000000000ull;) prog_poll(), SDL_Delay(1);   // (the compile thread's last)
    free(s_m.fly);
    if (s_m.uber.id) glDeleteProgram(s_m.uber.id);
    if (s_m.vs) glDeleteShader(s_m.vs);
    for (u32 i = 0; s_m.slot && i < PROG_SLOTS; i++)
        if (s_m.slot[i].p) glDeleteProgram(s_m.slot[i].p->id), free(s_m.slot[i].p);
    free(s_m.slot);
    if (s_m.img_prog) glDeleteProgram(s_m.img_prog);
    for (int c = 0; c < BONE_CLASSES; c++) pool_free(&s_m.bones_pool[c]);
    pool_free(&s_m.rtab_pool);
    if (s_m.bones_none) glDeleteTextures(1, &s_m.bones_none);
    free(s_m.tcache);
    free(s_m.arena);
    if (s_m.white) glDeleteTextures(1, &s_m.white);
    if (s_m.img_vbo) glDeleteBuffers(1, &s_m.img_vbo);
    if (s_m.img_vao) glDeleteVertexArrays(1, &s_m.img_vao);
    memset(&s_m, 0, sizeof s_m);
}

static GLuint upload_rgba(const u8 *rgba, u32 w, u32 h)
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
    return t;
}

MeshGpu *mesh_upload(const RmModel *m)
{
    MeshGpu *g = mesh_upload_begin(m);
    MeshUploadCursor cur = { 0, 0 };
    mesh_upload_step(g, m, &cur, SIZE_MAX);
    return g;
}

bool mesh_upload_step(MeshGpu *g, const RmModel *m, MeshUploadCursor *cur, size_t max_bytes)
{
    GPU_FWD(mesh_gpu_upload_step(g, m, cur, max_bytes));
    if (!gfx_gl_guard("mesh")) return false;
    size_t sent = 0;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    // cur->row counts rows down the texture's whole chain: level 0's, then level 1's ...
    while (cur->tex < m->nt && cur->tex < g->ntex) {
        const RmTexture *t = &m->t[cur->tex];
        const u32 levels = rm_texture_levels(t);
        glBindTexture(GL_TEXTURE_2D, g->tex[cur->tex]);
        if (cur->row == 0) { // storage first (every level), then the rows into it
            for (u32 l = 0; l < levels; l++)
                glTexImage2D(GL_TEXTURE_2D, (GLint)l, GL_RGBA8, (GLsizei)rm_level_dim(t->w, l), (GLsizei)rm_level_dim(t->h, l), 0, GL_RGBA,
                             GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)levels - 1);   // (complete with the levels it has)
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            if (g->tex_levels) g->tex_levels[cur->tex] = (u8)levels;
        }
        u32 l = 0, r0 = 0;   // the level the cursor is in, and the chain row its first row is
        while (l + 1 < levels && cur->row >= r0 + rm_level_dim(t->h, l)) r0 += rm_level_dim(t->h, l), l++;
        const u32 lw = rm_level_dim(t->w, l), lh = rm_level_dim(t->h, l), row = cur->row - r0;
        size_t row_bytes = (size_t)lw * 4;
        u32 rows = lh - row;
        if (max_bytes != SIZE_MAX && row_bytes) {
            size_t left = max_bytes > sent ? max_bytes - sent : 0;
            u32 fit = (u32)(left / row_bytes);
            if (fit < 1) fit = 1;
            if (fit < rows) rows = fit;
        }
        if (t->rgba && rows)
            glTexSubImage2D(GL_TEXTURE_2D, (GLint)l, 0, (GLint)row, (GLsizei)lw, (GLsizei)rows, GL_RGBA, GL_UNSIGNED_BYTE,
                            t->rgba + rm_texture_level(t->w, t->h, l) + row_bytes * row);
        sent += row_bytes * rows;
        cur->row += rows;
        if (l + 1 >= levels && row + rows >= lh) {
            g->bytes += rm_chain_bytes(t->w, t->h, levels);
            cur->tex++;
            cur->row = 0;
        }
        if (sent >= max_bytes) break;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    return cur->tex >= m->nt || cur->tex >= g->ntex;
}

static bool s_wire_retain;   // mesh_wire_retain
static s32 s_wire_target;   // MeshTargets open (their draws aren't the frame's: never in a wireframe)
void mesh_wire_retain(bool on) { s_wire_retain = on; }
void mesh_set_lazy_programs(bool on) { g_msh.lazy_programs = on; }

bool mesh_part_bounds(const MeshGpu *g, u32 part, const Mat43 *pal, u32 npal, f32 mn[3], f32 mx[3])
{
    return g && g->wire && meshwire_part_bounds(g->wire, g->d, g->nd, g->p, g->np, part, pal, npal, mn, mx);
}

static MeshGpu *upload_begin_backend(const RmModel *m);
static void observe(const RmModel *m);
MeshGpu *mesh_upload_begin(const RmModel *m)
{
    observe(m);   // (the shader job's records: mesh_programs_observe)
    MeshGpu *g = upload_begin_backend(m);
    if (g && s_wire_retain) {
        g->wire = meshwire_src_make(m);
        g->bytes += meshwire_src_bytes(g->wire);
    }
    return g;
}

static MeshGpu *upload_begin_backend(const RmModel *m)
{
    GPU_FWD(mesh_gpu_upload_begin(m));
    if (!gfx_gl_guard("mesh")) return NULL;
    MeshGpu *g = calloc(1, sizeof *g);
    glGenVertexArrays(1, &g->vao);
    glGenBuffers(1, &g->vbo);
    glBindVertexArray(g->vao);
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(m->nv * sizeof(RmVertex)), m->v, GL_STATIC_DRAW);
    const GLsizei st = sizeof(RmVertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, (const void *)offsetof(RmVertex, pos));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, (const void *)offsetof(RmVertex, uv0));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, st, (const void *)offsetof(RmVertex, uv1));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, st, (const void *)offsetof(RmVertex, color));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 1, GL_UNSIGNED_SHORT, GL_FALSE, st, (const void *)offsetof(RmVertex, bone));
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 4, GL_BYTE, GL_FALSE, st, (const void *)offsetof(RmVertex, nrm));
    glEnableVertexAttribArray(6);
    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, st, (const void *)offsetof(RmVertex, uv2));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    g->bytes = m->nv * sizeof(RmVertex);
    g->ntex = m->nt;
    g->tex = calloc(m->nt ? m->nt : 1, sizeof *g->tex);
    g->tex_target = calloc(m->nt ? m->nt : 1, sizeof *g->tex_target);
    g->tex_levels = calloc(m->nt ? m->nt : 1, 1);
    g->rmap = calloc(m->nt ? m->nt : 1, sizeof *g->rmap);
    if (m->nt) glGenTextures((GLsizei)m->nt, g->tex);
    g->nd = m->nd;
    g->d = malloc(sizeof *g->d * (m->nd ? m->nd : 1));
    memcpy(g->d, m->d, sizeof *g->d * m->nd);
    g->d0 = NULL;
    g->np = m->np;
    g->p = malloc(sizeof *g->p * (m->np ? m->np : 1));
    memcpy(g->p, m->p, sizeof *g->p * m->np);
    if (!g_msh.lazy_programs) gl_programs_want(m);   // its materials' programs, queued for mesh_programs_pump (a loading screen's)
    return g;
}

void mesh_destroy(MeshGpu *g)
{
    if (g) meshwire_src_free(g->wire), g->wire = NULL;
    GPU_FWDV(mesh_gpu_destroy(g));
    if (!g) return;
    if (g->ntex) glDeleteTextures((GLsizei)g->ntex, g->tex);
    for (u32 i = 0; g->rmap && i < g->ntex; i++)
        if (g->rmap[i]) glDeleteTextures(1, &g->rmap[i]);
    free(g->rmap);
    free(g->dreg);
    free(g->dfog);
    glDeleteBuffers(1, &g->vbo);
    glDeleteVertexArrays(1, &g->vao);
    free(g->tex);
    free(g->tex_target);
    free(g->tex_levels);
    free(g->d);
    free(g->d0);
    free(g->p);
    free(g);
}

size_t mesh_gpu_bytes(const MeshGpu *g) { return g ? g->bytes : 0; }

static GLint gl_wrap(u8 w) { return w == RM_WRAP_CLAMP ? GL_CLAMP_TO_EDGE : w == RM_WRAP_MIRROR ? GL_MIRRORED_REPEAT : GL_REPEAT; }

static void bind_tex(const MeshGpu *g, u32 unit, s32 t, const RmDraw *d, int map)
{
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, t >= 0 && (u32)t < g->ntex ? (g->tex_target[t] ? g->tex_target[t] : g->tex[t]) : s_m.white);
    if (t < 0) return;
    const bool pt = (d->flags & RM_FILTER_POINT) != 0;
    GLint f = pt ? GL_NEAREST : GL_LINEAR, fmin = f;
    // the texture's mip chain (RmDraw.mip): only a texture of the model's own with levels (a render target has one)
    const bool chain = (u32)t < g->ntex && !g->tex_target[t] && g->tex_levels && g->tex_levels[t] > 1 && map < RM_MAPS;
    const u8 mip = chain ? RM_MIP_MODE(d->mip[map]) : RM_MIP_NONE;
    if (mip == RM_MIP_LINEAR) fmin = pt ? GL_NEAREST_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_LINEAR;
    else if (mip == RM_MIP_NEAREST) fmin = pt ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, fmin);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
    if (chain) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, mip ? (f32)d->lod_bias[map] / 8.0F : 0.0F);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl_wrap(d->wrap[map][0]));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl_wrap(d->wrap[map][1]));
}

static GLenum gl_bf(u8 f, GLenum dflt)
{
    switch (f) {
    case RM_BF_ZERO: return GL_ZERO;
    case RM_BF_ONE: return GL_ONE;
    case RM_BF_SRC_COLOR: return GL_SRC_COLOR;
    case RM_BF_INV_SRC_COLOR: return GL_ONE_MINUS_SRC_COLOR;
    case RM_BF_DST_COLOR: return GL_DST_COLOR;
    case RM_BF_INV_DST_COLOR: return GL_ONE_MINUS_DST_COLOR;
    case RM_BF_SRC_ALPHA: return GL_SRC_ALPHA;
    case RM_BF_INV_SRC_ALPHA: return GL_ONE_MINUS_SRC_ALPHA;
    case RM_BF_DST_ALPHA: return GL_DST_ALPHA;
    case RM_BF_INV_DST_ALPHA: return GL_ONE_MINUS_DST_ALPHA;
    default: return dflt;
    }
}

#include "depthcheck.h"
static void set_state(const RmDraw *d, const MeshView *v)
{
    DEPTHCHECK(d, v);
    if (!v->no_depth && g_msh.capture != MESH_CAPTURE_WIRE_XRAY && (d->flags & RM_ZTEST)) glEnable(GL_DEPTH_TEST);
    else glDisable(GL_DEPTH_TEST);
    glDepthFunc(g_msh.depth_behind ? GL_GEQUAL : GL_LEQUAL);
    // A blending draw writes depth only in the cut-out and opaque passes (layers 2 and 3: HSD's TEXEDGE
    // draws update Z), or anywhere with RM_ZWRITE_BLEND (GX's z update)
    glDepthMask((!v->no_depth && (d->flags & RM_ZWRITE) && (!(d->flags & RM_BLEND) || d->layer >= 2 || (d->flags & RM_ZWRITE_BLEND))) ? GL_TRUE : GL_FALSE);
    if ((d->flags & (RM_CULL_BACK | RM_CULL_FRONT)) && !(g_msh.xray_both && g_msh.capture == MESH_CAPTURE_WIRE_XRAY)) {
        glEnable(GL_CULL_FACE);
        glCullFace((d->flags & RM_CULL_BACK) && (d->flags & RM_CULL_FRONT) ? GL_FRONT_AND_BACK
                   : (d->flags & RM_CULL_BACK)                            ? GL_BACK
                                                                          : GL_FRONT);
    } else {
        glDisable(GL_CULL_FACE);
    }
    glBlendEquation(GL_FUNC_ADD);
    if (d->flags & RM_BLEND) {
        glEnable(GL_BLEND);
        if (d->flags & RM_BLEND_SUB) {   // GX_BM_SUBTRACT: dst - src, the destination alpha kept
            glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
            glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
        } else {
            glBlendFuncSeparate(gl_bf(d->blend_src, GL_SRC_ALPHA), gl_bf(d->blend_dst, GL_ONE_MINUS_SRC_ALPHA), GL_ONE,
                                GL_ONE_MINUS_SRC_ALPHA);
        }
    } else if (v->tint[3] < 1.0F) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }
    if ((d->flags & RM_DECAL) && !g_msh.depth_behind) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-1.0F, -2.0F);
    } else {
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
}

// The stage program's uniforms (RM_STAGED).
static void set_staged(const RmDraw *d)
{
    GLint sc[RM_STAGES * 4], sa[RM_STAGES * 4], so[RM_STAGES * 4];
    f32 sk[RM_STAGES * 4];
    u32 n = d->nstages > RM_STAGES ? RM_STAGES : d->nstages;
    for (u32 s = 0; s < n; s++) {
        const RmStage *st = &d->stage[s];
        for (int k = 0; k < 4; k++) {
            sc[s * 4 + k] = st->cin[k];
            sa[s * 4 + k] = st->ain[k];
            sk[s * 4 + k] = (f32)st->k[k] / 255.0F;
        }
        so[s * 4 + 0] = st->cop | (st->cbias << 2) | (st->cscale << 4) | (st->cclamp ? 64 : 0);
        so[s * 4 + 1] = st->aop | (st->abias << 2) | (st->ascale << 4) | (st->aclamp ? 64 : 0);
        so[s * 4 + 2] = st->map;
        so[s * 4 + 3] = st->tswap;
    }
    if (n) {
        glUniform4iv(s_m.cur->u_sc, (GLsizei)n, sc);
        glUniform4iv(s_m.cur->u_sa, (GLsizei)n, sa);
        glUniform4iv(s_m.cur->u_so, (GLsizei)n, so);
        glUniform4fv(s_m.cur->u_sk, (GLsizei)n, sk);
    }
    glUniform1i(s_m.cur->u_nst, (GLint)n);
    glUniform1i(s_m.cur->u_chan, d->chan);
    const f32 amb[4] = { d->amb[0] / 255.0F, d->amb[1] / 255.0F, d->amb[2] / 255.0F, d->amb[3] / 255.0F };
    glUniform4fv(s_m.cur->u_amb, 1, amb);
    glUniform1f(s_m.cur->u_shin, d->shininess);
    GLint tg[4] = { d->texgen[0], d->texgen[1], d->texgen[2], d->texgen[3] };
    glUniform4iv(s_m.cur->u_texgen, 1, tg);
    f32 tms[RM_MAPS * 4], tmt[RM_MAPS * 4];
    for (int k = 0; k < RM_MAPS; k++) {
        const f32 *m = d->texmtx[k];
        tms[k * 4 + 0] = m[0], tms[k * 4 + 1] = m[1], tms[k * 4 + 2] = m[2], tms[k * 4 + 3] = 0.0F;
        tmt[k * 4 + 0] = m[3], tmt[k * 4 + 1] = m[4], tmt[k * 4 + 2] = m[5], tmt[k * 4 + 3] = 0.0F;
    }
    glUniform4fv(s_m.cur->u_tms, RM_MAPS, tms);
    glUniform4fv(s_m.cur->u_tmt, RM_MAPS, tmt);
}

// The view's lights and fog (MeshView.nlights, fog_*), once per mesh_draw.
static void set_lights(const MeshView *v)
{
    f32 pos[MESH_MAX_LIGHTS * 4], col[MESH_MAX_LIGHTS * 4], dir[MESH_MAX_LIGHTS * 3], la[MESH_MAX_LIGHTS * 3],
        lk[MESH_MAX_LIGHTS * 3];
    u32 n = 0;
    Vec3 sdir = v->light_dir;
    f32 scol[3] = { v->light_col[0], v->light_col[1], v->light_col[2] };
    bool spec = false;
    for (u32 i = 0; i < v->nlights && i < MESH_MAX_LIGHTS; i++) {
        const MeshLight *l = &v->lights[i];
        if (l->specular && !spec && l->type == MESH_LIGHT_INFINITE) {
            sdir = l->pos;
            memcpy(scol, l->col, sizeof scol);
            spec = true;
        }
        if (!l->diffuse && !l->specular) continue;
        pos[n * 4 + 0] = l->pos.x, pos[n * 4 + 1] = l->pos.y, pos[n * 4 + 2] = l->pos.z;
        pos[n * 4 + 3] = l->type == MESH_LIGHT_INFINITE ? 0.0F : 1.0F;
        col[n * 4 + 0] = l->col[0], col[n * 4 + 1] = l->col[1], col[n * 4 + 2] = l->col[2];
        col[n * 4 + 3] = (f32)((l->diffuse ? 1 : 0) | (l->specular ? 2 : 0));
        dir[n * 3 + 0] = l->dir.x, dir[n * 3 + 1] = l->dir.y, dir[n * 3 + 2] = l->dir.z;
        for (int k = 0; k < 3; k++) la[n * 3 + k] = l->a[k], lk[n * 3 + k] = l->k[k];
        n++;
    }
    if (v->nlights && !spec) scol[0] = scol[1] = scol[2] = 0.0F;   // no specular light: channel 1 black
    glUniform1i(s_m.cur->u_nl, v->nlights ? (GLint)(n ? n : 0) : 0);
    if (v->nlights && !n) {
        // Lights, none of them diffuse: only the ambient lights channel 0.
        pos[0] = pos[1] = pos[2] = pos[3] = 0.0F;
        col[0] = col[1] = col[2] = col[3] = 0.0F;
        n = 1;
        glUniform1i(s_m.cur->u_nl, 1);
    }
    if (n) {
        glUniform4fv(s_m.cur->u_lpos, (GLsizei)n, pos);
        glUniform4fv(s_m.cur->u_lcol, (GLsizei)n, col);
        glUniform3fv(s_m.cur->u_ldir, (GLsizei)n, dir);
        glUniform3fv(s_m.cur->u_la, (GLsizei)n, la);
        glUniform3fv(s_m.cur->u_lk, (GLsizei)n, lk);
    }
    glUniform3fv(s_m.cur->u_sdir, 1, &sdir.x);
    glUniform3fv(s_m.cur->u_scol, 1, scol);
    GLint fog[2] = { v->fog_type, v->fog_range ? 1 : 0 };
    glUniform2iv(s_m.cur->u_fog, 1, fog);
    f32 fp[2] = { v->fog_start, v->fog_end };
    glUniform2fv(s_m.cur->u_fogp, 1, fp);
    glUniform3fv(s_m.cur->u_fogc, 1, v->fog_col);
}

void mesh_set_part_material(MeshGpu *g, u32 part, const RmDraw *tmpl)
{
    if (!g || part >= g->np) return;
    const RmPart *p = &g->p[part];
    if (!tmpl) {
        if (g->d0) memcpy(&g->d[p->first_draw], &g->d0[p->first_draw], sizeof *g->d * p->ndraws);
        return;
    }
    if (!g->d0) {
        g->d0 = malloc(sizeof *g->d0 * (g->nd ? g->nd : 1));
        memcpy(g->d0, g->d, sizeof *g->d0 * g->nd);
    }
    for (u32 k = 0; k < p->ndraws; k++) {
        RmDraw *d = &g->d[p->first_draw + k];
        u32 first = d->first, count = d->count, cull = d->flags & (RM_CULL_BACK | RM_CULL_FRONT);
        *d = *tmpl;
        d->first = first;
        d->count = count;
        d->flags = (tmpl->flags & ~(u32)(RM_CULL_BACK | RM_CULL_FRONT)) | cull;
    }
}

void mesh_set_draw_texmtx(MeshGpu *g, u32 draw, u32 map, const f32 *mtx)
{
    if (!g || draw >= g->nd || map >= RM_MAPS || !mtx) return;
    memcpy(g->d[draw].texmtx[map], mtx, sizeof g->d[draw].texmtx[map]);
}

void mesh_set_draw_tex(MeshGpu *g, u32 draw, u32 map, s32 tex)
{
    if (!g || draw >= g->nd || map >= RM_MAPS || tex >= (s32)g->ntex) return;
    g->d[draw].tex[map] = tex;
}

void mesh_set_draw_stage_k(MeshGpu *g, u32 draw, u32 stage, const u8 *rgba)
{
    if (!g || draw >= g->nd || stage >= RM_STAGES || !rgba) return;
    memcpy(g->d[draw].stage[stage].k, rgba, 4);
}

// (common to both halves: the per-draw table is read by each half's draw loop)
void mesh_set_draw_fog(MeshGpu *g, u32 draw, const f32 *p, const f32 *rgb)
{
    if (!g || draw >= g->nd) return;
    if (!g->dfog) {
        if (!p) return;
        g->dfog = calloc(g->nd, sizeof *g->dfog);
    }
    f32 *o = g->dfog[draw];
    memset(o, 0, sizeof g->dfog[0]);
    if (!p) return;
    memcpy(o, p, 4 * sizeof *o);
    if (rgb) memcpy(o + 4, rgb, 3 * sizeof *o);
    o[7] = 1.0F;
}

void mesh_set_part_texmtx(MeshGpu *g, u32 part, u32 map, const f32 *mtx)
{
    if (!g || part >= g->np || map >= RM_MAPS || !mtx) return;
    const RmPart *p = &g->p[part];
    for (u32 k = 0; k < p->ndraws; k++) memcpy(g->d[p->first_draw + k].texmtx[map], mtx, sizeof g->d[0].texmtx[map]);
}

u32 mesh_part_count(const MeshGpu *g) { return g ? g->np : 0; }

void mesh_set_regions(MeshGpu *g, s32 tex, const u8 *ids, u32 w, u32 h)
{
    GPU_FWDV(mesh_gpu_set_regions(g, tex, ids, w, h));
    if (!g || tex < 0 || (u32)tex >= g->ntex) return;
    if (g->rmap[tex] && (!ids || !w || !h)) {
        glDeleteTextures(1, &g->rmap[tex]);
        g->rmap[tex] = 0;
        return;
    }
    if (!ids || !w || !h) return;
    if (!g->rmap[tex]) glGenTextures(1, &g->rmap[tex]);
    glBindTexture(GL_TEXTURE_2D, g->rmap[tex]);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, (GLsizei)w, (GLsizei)h, 0, GL_RED, GL_UNSIGNED_BYTE, ids);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    g->bytes += (size_t)w * h;
}

void mesh_set_draw_regions(MeshGpu *g, const u8 *ids, u32 ndraws)
{
    if (!g) return;
    free(g->dreg);
    g->dreg = NULL;
    if (!ids || !ndraws) return;
    g->dreg = calloc(g->nd ? g->nd : 1, 1);
    memcpy(g->dreg, ids, ndraws < g->nd ? ndraws : g->nd);
}

// A flat draw's colour source moved by region r's transform (the CPU side of the shader's arithmetic): the
// constant its colour comes from (skinbuild.h rm_color_source). The vertex colour is the vertex stage's (u_rvc).
void mesh_flat_recolor(RmDraw *d, s32 src, const f32 *xf)
{
    u8 *c = src == RM_CSRC_PRIM ? d->prim : src == RM_CSRC_ENV ? d->env : src >= RM_CSRC_KONST ? d->stage[src - RM_CSRC_KONST].k : NULL;
    if (!c) return;
    f32 lab[3], out[3], rgb[3];
    sk_srgb8_to_oklab(c, lab);
    sk_apply(xf, lab, out);
    sk_oklab_to_srgb(out, rgb);
    for (int k = 0; k < 3; k++) {
        f32 v = rgb[k] * 255.0F + 0.5F;
        c[k] = (u8)(v <= 0.0F ? 0.0F : v >= 255.0F ? 255.0F : v);
    }
}

void mesh_set_capture(int mode) { g_msh.capture = mode; }
int mesh_capture(void) { return g_msh.capture; }
void mesh_set_capture_tag(u32 tag) { g_msh.cap_tag = tag; }
void mesh_set_capture_wire(const f32 p[12]) { memcpy(g_msh.wire_p, p, sizeof g_msh.wire_p); }
void mesh_set_shed(const f32 p[MESH_SHED_N * 4]) { memcpy(g_msh.shed_p, p, sizeof g_msh.shed_p); }
void mesh_set_shed_bones(const f32 *joints, u32 n)
{
    memset(g_msh.shx_p, 0, sizeof g_msh.shx_p);
    if (joints) memcpy(g_msh.shx_p, joints, sizeof(f32) * 4u * (n < MESH_SHED_SEGS ? n : MESH_SHED_SEGS));
}
void mesh_set_shed_anchors(MeshTarget *anchors) { g_msh.shed_anc = anchors; }
void mesh_set_wire_in(const f32 p[MESH_WIN_N * 4], MeshTarget *anchors)
{
    if (p) memcpy(g_msh.win_p, p, sizeof g_msh.win_p);
    else memset(g_msh.win_p, 0, sizeof g_msh.win_p);
    g_msh.win_anc = anchors;
}
void mesh_wire_in_restart(u32 first, u32 limit) { g_msh.win_next = first, g_msh.win_lim = limit; }
u32 mesh_wire_in_next(void) { return g_msh.win_next; }
void mesh_set_wire_xray_both(bool on) { g_msh.xray_both = on; }
void mesh_set_wire_trace(const f32 p[MESH_WTR_N * 4], MeshTarget *data)
{
    if (p && data) memcpy(g_msh.wtr_p, p, sizeof g_msh.wtr_p);
    else memset(g_msh.wtr_p, 0, sizeof g_msh.wtr_p);
    g_msh.wtr_data = p ? data : NULL;
}

void mesh_set_recolor(const f32 *xf, u32 nregions)
{
    g_msh.rc_xf = xf;
    g_msh.rc_n = xf ? (nregions > RTAB_W / 2 ? RTAB_W / 2 : nregions) : 0;
}

// Bind a program for the next draw, with the current mesh_draw's view uniforms if it doesn't hold them yet.
static void prog_use(MeshProg *p)
{
    if (s_m.cur != p) glUseProgram(p->id), s_m.cur = p;
    if (p->view_gen == s_m.view_gen) return;
    p->view_gen = s_m.view_gen;
    const MeshView *v = s_m.view;
    glUniformMatrix4fv(p->u_vp, 1, GL_FALSE, v->view_proj);
    glUniformMatrix4fv(p->u_view, 1, GL_FALSE, v->view);
    glUniform3fv(p->u_light_dir, 1, &v->light_dir.x);
    glUniform3fv(p->u_light_col, 1, v->light_col);
    glUniform3fv(p->u_ambient, 1, v->ambient);
    glUniform4fv(p->u_tint, 1, v->tint);
    glUniform2fv(p->u_clipy, 1, v->clip_below);
    {   // the overlay (mesh_set_overlay): its light's direction into eye space with the view
        const MeshOverlay *o = &s_m.ovl;
        bool lit = o->add[0] > 0.0F || o->add[1] > 0.0F || o->add[2] > 0.0F || o->mul[0] > 0.0F || o->mul[1] > 0.0F ||
                   o->mul[2] > 0.0F;
        const f32 *m = v->view;
        f32 d[3] = { m[0] * o->dir.x + m[4] * o->dir.y + m[8] * o->dir.z, m[1] * o->dir.x + m[5] * o->dir.y + m[9] * o->dir.z,
                     m[2] * o->dir.x + m[6] * o->dir.y + m[10] * o->dir.z };
        f32 l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l > 0.0F) d[0] /= l, d[1] /= l, d[2] /= l;
        glUniform4fv(p->u_ovc, 1, o->col);
        glUniform4f(p->u_ova, o->add[0], o->add[1], o->add[2], lit ? 1.0F : 0.0F);
        glUniform4f(p->u_ovm, o->mul[0], o->mul[1], o->mul[2], o->linear >= 1.0F ? o->linear : 0.0F);
        glUniform3fv(p->u_ovd, 1, d);
        glUniform4fv(p->u_ovi, 1, o->ink);
        glUniform4f(p->u_ovh, o->hue[0], o->hue[1], 0.0F, 0.0F);
    }
    set_lights(v);
    glUniform2i(p->u_amode, v->amb_mode, v->linear ? (v->game_light ? 2 : 1) : 0);
    if (v->amb_mode) {
        glUniform3fv(p->u_asky, 1, v->amb_sky);
        glUniform3fv(p->u_agnd, 1, v->amb_ground);
        glUniform3fv(p->u_fsky, 1, v->fres_sky);
        glUniform3fv(p->u_fgnd, 1, v->fres_ground);
        glUniform4fv(p->u_sh, 3, &v->sh[0][0]);
        glUniform4fv(p->u_srim, 1, v->rim_scene);
    }
    glUniform3fv(p->u_csc, 1, v->char_shadow);
    glUniform3fv(p->u_s4rg, 1, v->s4_refl);
    glUniform4fv(p->u_s4cube, 6, &v->s4_cube[0][0]);
    glUniform1i(p->u_glut, v->lut ? (v->hdr ? 2 : 1) : 0);
    glUniform4fv(p->u_bkd, 1, v->bake_dir);
    glUniformMatrix4fv(p->u_shm, 1, GL_FALSE, v->shadow_m);
    glUniform4f(p->u_shp, v->shadow_p[0], v->shadow_p[1], v->shadow_p[2], v->shadow && g_msh.capture != MESH_CAPTURE_DEPTH ? v->shadow_p[3] : 0.0F);
    glUniform4fv(p->u_bkc, 1, v->bake_col);
    glUniform4fv(p->u_ufog, 1, v->ufog);
    glUniform4fv(p->u_skys, 1, v->sky_sun);
    glUniform4fv(p->u_skyc, 1, v->sky_glow);
    glUniform3f(p->u_iblr, v->ibl ? v->ibl_k[0] : 0.0F, v->ibl_k[1], v->ibl ? 1.0F : 0.0F);
    glUniformMatrix4fv(p->u_tproj, 1, GL_FALSE, v->tex_proj);
    glUniform1i(p->u_cap, g_msh.capture);
    {   // (the LIMB mode samples the shed anchors, the GPU backend's alone: off here)
        static const f32 kNone[MESH_SHED_N * 4];
        glUniform4fv(p->u_shd, MESH_SHED_N, g_msh.shed_p[19] > 0.5F ? kNone : g_msh.shed_p);
    }
    // the look (mesh_set_look; never in a capture)
    const MeshLook *lk = &g_msh.look;
    const bool lon = lk->on && !g_msh.capture;
    glUniform1i(p->u_lon, lon ? 1 : 0);
    glUniform1f(p->u_lkwr, lon ? lk->light[3] : 0.0F);
    if (lon) {
        glUniform4fv(p->u_lkg, 1, lk->grade);
        glUniform4fv(p->u_lkh, 1, lk->grade2);
        glUniform3fv(p->u_lkw, 1, lk->wb);
        glUniform4fv(p->u_lkl, 1, lk->light);
        glUniform3fv(p->u_lkr, 1, lk->rim_col);
        glUniform2fv(p->u_lku, 1, lk->lut);
    }
}

void mesh_set_depth_behind(bool on) { g_msh.depth_behind = on; }
void mesh_set_image_over_depth(bool on) { g_msh.image_over_depth = on; }

void mesh_set_overlay(const MeshOverlay *o)
{
    if (o) g_msh.ovl_next = *o;
    else memset(&g_msh.ovl_next, 0, sizeof g_msh.ovl_next);
}

void mesh_set_look(const MeshLook *l)
{
    if (l && l->on) g_msh.look = *l;
    else memset(&g_msh.look, 0, sizeof g_msh.look);
}

// mesh_set_suppress: draws, clears and images are dropped (a fighters-only frame for comparisons)
void mesh_set_suppress(bool on) { g_msh.suppress = on; }

// mesh_set_draw_skip: the draws of g whose skip[] is set are left out of its draws until it is cleared (g NULL)
void mesh_set_draw_skip(const MeshGpu *g, const u8 *skip, u32 ndraws)
{
    g_msh.skip_g = skip ? g : NULL, g_msh.skip = skip, g_msh.skip_n = skip ? ndraws : 0;
}

void mesh_draw(MeshGpu *g, const u32 *parts, u32 nparts, const Mat43 *bones, u32 nbones, const MeshView *v)
{
    if (meshwire_recording() && !s_wire_target && g_msh.capture == MESH_CAPTURE_OFF && !g_msh.suppress) {   // (the frame's wireframe)
        meshwire_palette(bones, nbones);
        if (g && g->wire && v) meshwire_add(g->wire, g->d, g->nd, g->p, g->np, parts, nparts, v->view_proj, v->mirror);
    }
    GPU_FWDV(mesh_gpu_draw(g, parts, nparts, bones, nbones, v));
    if (!g || !s_m.uber.id || g_msh.suppress) return;
    if (nbones > RM_MAX_BONES) nbones = RM_MAX_BONES;
    if (nbones == 0) nbones = 1;
    glActiveTexture(GL_TEXTURE0 + BONE_UNIT);
    if (bones) {   // this frame's texture of the same palette, else one from the pool, written
        u32 nf = nbones * 12, slot = TCACHE_SLOTS;
        u64 h = tcache_hash(&bones[0].m[0][0], nf, 0);
        GLuint have = tcache_find(&bones[0].m[0][0], nf, 0, h, &slot);
        if (have) {
            s_m.bones_tex = have;
            glBindTexture(GL_TEXTURE_2D, have);
        } else {
            for (u32 b = 0; b < nbones; b++) {
                const f32(*m)[3] = bones[b].m;
                f32 *o = &s_m.bones[b * 12];
                for (int c = 0; c < 3; c++) {
                    o[c * 4 + 0] = m[0][c];
                    o[c * 4 + 1] = m[1][c];
                    o[c * 4 + 2] = m[2][c];
                    o[c * 4 + 3] = m[3][c];
                }
            }
            u32 rows = (nbones + BONE_ROW - 1) / BONE_ROW, c = 0;
            while ((1u << c) < rows) c++;
            s_m.bones_tex = pool_take(&s_m.bones_pool[c]);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            // whole rows of BONE_ROW slots, then the last row's part
            u32 full = nbones / BONE_ROW, rest = nbones % BONE_ROW;
            if (full) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3 * BONE_ROW, (GLsizei)full, GL_RGBA, GL_FLOAT, s_m.bones);
            if (rest)
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, (GLint)full, 3 * (GLsizei)rest, 1, GL_RGBA, GL_FLOAT, &s_m.bones[full * BONE_ROW * 12]);
            if (slot < TCACHE_SLOTS) tcache_add(slot, &bones[0].m[0][0], nf, 0, h, s_m.bones_tex);
        }
    } else {
        glBindTexture(GL_TEXTURE_2D, s_m.bones_tex);
    }
    // The region layer (mesh_set_capture): every region map bound, under the identity, whatever the caller set.
    if (g_msh.capture == MESH_CAPTURE_REGION) {
        static f32 ident[(RTAB_W / 2) * SK_XF];
        if (ident[0] == 0.0F)
            for (u32 r = 0; r < RTAB_W / 2; r++) sk_identity(ident + (size_t)r * SK_XF);
        g_msh.rc_xf = ident, g_msh.rc_n = RTAB_W / 2;
    }
    bool rc = g_msh.rc_n > 0;
    if (rc) {   // this call's region transforms: 2 texels a region
        u32 n = g_msh.rc_n, nf = 8 * n, slot = TCACHE_SLOTS;
        glActiveTexture(GL_TEXTURE0 + RTAB_UNIT);
        u64 h = tcache_hash(g_msh.rc_xf, nf, 1);
        GLuint have = tcache_find(g_msh.rc_xf, nf, 1, h, &slot);
        if (have) {
            glBindTexture(GL_TEXTURE_2D, have);
        } else {
            GLuint t = pool_take(&s_m.rtab_pool);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)(2 * n), 1, GL_RGBA, GL_FLOAT, g_msh.rc_xf);
            if (slot < TCACHE_SLOTS) tcache_add(slot, g_msh.rc_xf, nf, 1, h, t);
        }
    }
    const f32 *rc_xf = g_msh.rc_xf;
    u32 rc_n = g_msh.rc_n;
    g_msh.rc_n = 0, g_msh.rc_xf = NULL;
    // this call's overlay (mesh_set_overlay: for this call only)
    s_m.ovl = g_msh.ovl_next;
    memset(&g_msh.ovl_next, 0, sizeof g_msh.ovl_next);
    // this call's view: each program it binds takes its uniforms once (prog_use)
    s_m.view = v;
    s_m.view_gen++;
    if (v->lut) {
        glActiveTexture(GL_TEXTURE0 + LUT_UNIT);
        glBindTexture(GL_TEXTURE_3D, v->lut->tex);
    }
    if (v->ibl) {
        glActiveTexture(GL_TEXTURE0 + IBL_UNIT);
        glBindTexture(GL_TEXTURE_2D, v->ibl->tex);
    }
    if (v->shadow && v->shadow_p[3] > 0.5F && g_msh.capture != MESH_CAPTURE_DEPTH) {
        glActiveTexture(GL_TEXTURE0 + SHADOW_UNIT);
        glBindTexture(GL_TEXTURE_2D, v->shadow->tex);
    }
    s_m.cur = NULL;
    // The N64 and GX front faces are counter-clockwise in their screen space; ours has y up, so the same.
    // A mirroring palette turns them over.
    glFrontFace(v->mirror ? GL_CW : GL_CCW);
    glBindVertexArray(g->vao);
    // Without the depth buffer the list order is the picture (the game's layered backgrounds), so
    // one pass in order; with it, opaque draws first, then translucent ones.
    // With it: opaque draws, then texture-edge ones (RmDraw.layer 2: GameCube cut-outs, HSD's TEXEDGE
    // pass), then translucent ones, each pass in part order.
    for (int pass = v->no_depth ? 3 : 0; pass < 4; pass++) {
        if (pass == 3 && !v->no_depth) break;
        if ((pass == 0 && v->xlu_only) || (pass >= 1 && pass <= 2 && v->opa_only)) continue;
        for (u32 pi = 0; pi < nparts; pi++) {
            if (parts[pi] >= g->np) continue;
            const RmPart *p = &g->p[parts[pi]];
            for (u32 k = 0; k < p->ndraws; k++) {
                const RmDraw *d = &g->d[p->first_draw + k];
                int dp = d->layer == 2 ? 1 : d->layer == 3 ? 0 : ((d->flags & RM_BLEND) || d->layer == 1) ? 2 : 0;
                if ((pass < 3 && dp != pass) || !d->count) continue;
                if (g_msh.skip_g == g && p->first_draw + k < g_msh.skip_n && g_msh.skip[p->first_draw + k]) continue;   // (mesh_set_draw_skip)
                // a flat draw under the recolour: its colour source moved by its region's transform (a copy of the
                // draw), its texture left as it is
                u32 fr = rc && g->dreg ? g->dreg[p->first_draw + k] : 0;
                RmDraw flat_d;
                s32 fsrc = RM_CSRC_NONE;
                if (fr && fr < rc_n) {
                    fsrc = rm_color_source(d);
                    if (fsrc != RM_CSRC_NONE && fsrc != RM_CSRC_VTX) {
                        flat_d = *d;
                        mesh_flat_recolor(&flat_d, fsrc, rc_xf + (size_t)fr * SK_XF);
                        d = &flat_d;
                    }
                } else {
                    fr = 0;
                }
                s32 rvc = fr && fsrc == RM_CSRC_VTX ? (s32)fr : 0;
                set_state(d, v);
                if (g_msh.capture >= MESH_CAPTURE_NORMAL) glDisable(GL_BLEND);   // data layers: the front surface's, unblended
                bool staged = (d->flags & RM_STAGED) != 0;
                int nmaps = staged ? RM_MAPS : 2, has = 0;
                for (int m = 0; m < nmaps; m++) {
                    bind_tex(g, (u32)m, d->tex[m], d, m);
                    if (d->tex[m] >= 0) has |= 1 << m;
                }
                // the recolour: each colour layer (a map read through UVs) whose texture has a region map, when the
                // call has a table and the draw isn't a flat one
                s32 want = 0;
                for (int m = 0; rc && !fr && m < nmaps; m++) {
                    if (!rm_draw_map_uv(d, m) || (u32)d->tex[m] >= g->ntex || !g->rmap[d->tex[m]]) continue;
                    glActiveTexture(GL_TEXTURE0 + kRmapUnit[m]);
                    glBindTexture(GL_TEXTURE_2D, g->rmap[d->tex[m]]);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl_wrap(d->wrap[m][0]));
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl_wrap(d->wrap[m][1]));
                    want |= 1 << m;
                }
                prog_use(prog_for(d, has, want));
                glUniform1i(s_m.cur->u_rvc, rvc);
                if (v->fog_type == MESH_FOG_S4) {   // the draw's own fog (mesh_set_draw_fog), max 0 when none
                    const f32 *fo = g->dfog ? g->dfog[p->first_draw + k] : NULL;
                    glUniform4f(s_m.cur->u_s4f, fo ? fo[0] : 0.0F, fo ? fo[1] : 0.0F, fo ? fo[2] : 0.0F, fo && fo[7] > 0.0F ? fo[3] : 0.0F);
                    if (fo) glUniform3fv(s_m.cur->u_fogc, 1, fo + 4);
                }
                if (g_msh.capture) {
                    glUniform1i(s_m.cur->u_capo, mesh_draw_additive(d) ? 2 : (d->flags & RM_BLEND) ? 0 : 1);
                    glUniform1i(s_m.cur->u_freg, g_msh.capture == MESH_CAPTURE_SLOT || g_msh.capture >= MESH_CAPTURE_WIRE ? (GLint)g_msh.cap_tag : (GLint)fr);
                    if (g_msh.capture >= MESH_CAPTURE_WIRE)
                        glUniform4fv(s_m.cur->u_wd0, 1, g_msh.wire_p), glUniform4fv(s_m.cur->u_wd1, 1, g_msh.wire_p + 4), glUniform4fv(s_m.cur->u_wd2, 1, g_msh.wire_p + 8);
                }
                glUniform1i(s_m.cur->u_has_tex, has);
                glUniform1i(s_m.cur->u_flags, (GLint)d->flags);
                glUniform1i(s_m.cur->u_rc, want);
                if (d->flags & (RM_PIXEL | RM_WATER)) {
                    bind_tex(g, RM_MAPS, d->nrm_tex, d, d->nrm_uv < RM_MAPS ? d->nrm_uv : 0);
                    bind_tex(g, RM_MAPS + 1, d->prm_tex, d, d->prm_uv < RM_MAPS ? d->prm_uv : 0);
                    glUniform2i(s_m.cur->u_pmap, d->nrm_tex >= 0 ? d->nrm_uv : -1, d->prm_tex >= 0 ? d->prm_uv : -1);
                    glUniform4fv(s_m.cur->u_pbr, 1, d->pbr);
                    glUniform4fv(s_m.cur->u_rim, 1, d->rim);
                    glUniform4fv(s_m.cur->u_sss, 1, d->sss);
                    glUniform4fv(s_m.cur->u_sss2, 1, d->sss2);
                    glUniform2f(s_m.cur->u_fres, (f32)d->fres_pow / 16.0F, d->fres_pow ? 1.0F : 0.0F);
                    glUniform1i(s_m.cur->u_s4, d->s4);
                    if (d->s4) {
                        glUniform4f(s_m.cur->u_s4spec, d->env[0] * (2.0F / 255.0F), d->env[1] * (2.0F / 255.0F), d->env[2] * (2.0F / 255.0F), 0.0F);
                        glUniform4f(s_m.cur->u_s4refl, d->prim[0] * (4.0F / 255.0F), d->prim[1] * (4.0F / 255.0F), d->prim[2] * (4.0F / 255.0F),
                                    d->prim[3] * (4.0F / 255.0F));
                    }
                }
                if (staged) {
                    set_staged(d);
                } else {
                    GLint c0c[4] = { d->cc[0].c[0], d->cc[0].c[1], d->cc[0].c[2], d->cc[0].c[3] };
                    GLint c0a[4] = { d->cc[0].a[0], d->cc[0].a[1], d->cc[0].a[2], d->cc[0].a[3] };
                    GLint c1c[4] = { d->cc[1].c[0], d->cc[1].c[1], d->cc[1].c[2], d->cc[1].c[3] };
                    GLint c1a[4] = { d->cc[1].a[0], d->cc[1].a[1], d->cc[1].a[2], d->cc[1].a[3] };
                    glUniform4iv(s_m.cur->u_cc0c, 1, c0c);
                    glUniform4iv(s_m.cur->u_cc0a, 1, c0a);
                    glUniform4iv(s_m.cur->u_cc1c, 1, c1c);
                    glUniform4iv(s_m.cur->u_cc1a, 1, c1a);
                    f32 prim[4] = { d->prim[0] / 255.0F, d->prim[1] / 255.0F, d->prim[2] / 255.0F, d->prim[3] / 255.0F };
                    f32 env[4] = { d->env[0] / 255.0F, d->env[1] / 255.0F, d->env[2] / 255.0F, d->env[3] / 255.0F };
                    glUniform4fv(s_m.cur->u_prim, 1, prim);
                    glUniform4fv(s_m.cur->u_env, 1, env);
                    glUniform1f(s_m.cur->u_primlod, d->prim_lod);
                    glUniform4f(s_m.cur->u_dcol, d->lcol[0] / 255.0F, d->lcol[1] / 255.0F, d->lcol[2] / 255.0F, d->lcol[3] ? 1.0F : 0.0F);
                    const f32 lamb[4] = { d->amb[0] / 255.0F, d->amb[1] / 255.0F, d->amb[2] / 255.0F, 1.0F };
                    glUniform4fv(s_m.cur->u_amb, 1, lamb);
                }
                glUniform1f(s_m.cur->u_alpha_ref, d->alpha_ref);
                glDrawArrays(GL_TRIANGLES, (GLint)d->first, (GLsizei)d->count);
            }
        }
    }
    glBindVertexArray(0);
    glUseProgram(0);
    s_m.cur = NULL;
    s_m.view = NULL;
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDepthMask(GL_TRUE);
    glFrontFace(GL_CCW);
}

// The gpu backend instances; the GL one draws each copy with its transform folded into the view (a uniform scale and a rotation: the
// lights turn the other way).
void mesh_draw_instanced(MeshGpu *g, const u32 *parts, u32 nparts, const Mat43 *bones, u32 nbones, const MeshView *v, const MeshInst *inst, u32 n)
{
    GPU_FWDV(mesh_gpu_draw_instanced(g, parts, nparts, bones, nbones, v, inst, n));
    for (u32 i = 0; i < n; i++) {
        const f32(*r)[4] = inst[i].r;
        const f32 m4[16] = { r[0][0], r[1][0], r[2][0], 0, r[0][1], r[1][1], r[2][1], 0, r[0][2], r[1][2], r[2][2], 0, r[0][3], r[1][3], r[2][3], 1 };
        MeshView w = *v;
        mesh_mat_mul(w.view_proj, v->view_proj, m4);
        mesh_mat_mul(w.view, v->view, m4);
        const f32 s2 = r[0][0] * r[0][0] + r[1][0] * r[1][0] + r[2][0] * r[2][0];   // (the scale squared)
        const Vec3 d = v->light_dir;
        w.light_dir = (Vec3){ (r[0][0] * d.x + r[1][0] * d.y + r[2][0] * d.z) / s2, (r[0][1] * d.x + r[1][1] * d.y + r[2][1] * d.z) / s2,
                              (r[0][2] * d.x + r[1][2] * d.y + r[2][2] * d.z) / s2 };
        const f32 l = sqrtf(w.light_dir.x * w.light_dir.x + w.light_dir.y * w.light_dir.y + w.light_dir.z * w.light_dir.z);
        if (l > 0.0F) w.light_dir.x /= l, w.light_dir.y /= l, w.light_dir.z /= l;
        mesh_draw(g, parts, nparts, bones, nbones, &w);
    }
}

void mesh_clear_color(f32 r, f32 g, f32 b)
{
    GPU_FWDV(mesh_gpu_clear_color(r, g, b));
    if (!gfx_gl_guard("mesh")) return;
    if (g_msh.suppress) return;
    glClearColor(r, g, b, 1.0F);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void mesh_clear_depth(void)
{
    GPU_FWDV(mesh_gpu_clear_depth());
    if (!gfx_gl_guard("mesh")) return;
    if (g_msh.suppress) return;
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
}

static MeshTarget *target_create(u32 w, u32 h, bool fl)
{
    GPU_FWD(mesh_gpu_target_create(w, h, fl));
    if (!gfx_gl_guard("mesh")) return NULL;
    MeshTarget *t = calloc(1, sizeof *t);
    t->w = w, t->h = h, t->fl = fl;
    glGenTextures(1, &t->tex);
    glBindTexture(GL_TEXTURE_2D, t->tex);
    if (fl) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_FLOAT, NULL);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenRenderbuffers(1, &t->depth);
    glBindRenderbuffer(GL_RENDERBUFFER, t->depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, (GLsizei)w, (GLsizei)h);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    GLint prev;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
    glGenFramebuffers(1, &t->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t->depth);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
    if (!ok) {
        mesh_target_destroy(t);
        return NULL;
    }
    return t;
}

MeshTarget *mesh_target_create(u32 w, u32 h) { return target_create(w, h, false); }
MeshTarget *mesh_target_create_float(u32 w, u32 h) { return target_create(w, h, true); }

bool mesh_target_read(MeshTarget *t, f32 *rgba)
{
    GPU_FWD(mesh_gpu_target_read(t, rgba));
    if (!t || !t->fl) return false;
    GLint prev;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, (GLsizei)t->w, (GLsizei)t->h, GL_RGBA, GL_FLOAT, rgba);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
    // the GPU has done everything before: the tables' textures are all free again (the bakes draw no frames)
    s_m.epoch += MESH_FRAMES_IN_FLIGHT;
    tcache_clear();
    return glGetError() == GL_NO_ERROR;
}

bool mesh_target_read_channel(MeshTarget *t, int ch, f32 *out)
{
    if (!t || !t->fl || ch < 0 || ch > 2) return false;
#ifdef SM_GPU
    if (!gfx_gl_active) {   // (the SDL_GPU backend reads every channel: the one asked for picked out)
        f32 *rgba = malloc((size_t)t->w * t->h * 4 * sizeof(f32));
        const bool ok = rgba && mesh_gpu_target_read(t, rgba);
        for (size_t i = 0; ok && i < (size_t)t->w * t->h; i++) out[i] = rgba[i * 4 + (size_t)ch];
        free(rgba);
        return ok;
    }
#endif
    GLint prev;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    static const GLenum kFmt[3] = { GL_RED, GL_GREEN, GL_BLUE };
    glReadPixels(0, 0, (GLsizei)t->w, (GLsizei)t->h, kFmt[ch], GL_FLOAT, out);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
    s_m.epoch += MESH_FRAMES_IN_FLIGHT;   // (as mesh_target_read)
    tcache_clear();
    return glGetError() == GL_NO_ERROR;
}

bool mesh_target_write(MeshTarget *t, const f32 *rgba, u32 rows)
{
    GPU_FWD(mesh_gpu_target_write(t, rgba, rows));
    if (!t || !t->fl || !rgba || !rows || rows > t->h || !gfx_gl_active) return false;
    glBindTexture(GL_TEXTURE_2D, t->tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)t->w, (GLsizei)rows, GL_RGBA, GL_FLOAT, rgba);
    glBindTexture(GL_TEXTURE_2D, 0);
    return glGetError() == GL_NO_ERROR;
}

bool mesh_target_read_start(MeshTarget *t)
{
    GPU_FWD(mesh_gpu_target_read_start(t));
    return t && t->fl;
}

int mesh_target_read_poll(MeshTarget *t, f32 *rgba)
{
    GPU_FWD(mesh_gpu_target_read_poll(t, rgba));
    return mesh_target_read(t, rgba) ? 1 : -1;
}

void mesh_target_clear(MeshTarget *t, f32 r, f32 g, f32 b, f32 a)
{
    GPU_FWDV(mesh_gpu_target_clear(t, r, g, b, a));
    if (!t || !gfx_gl_active) return;
    GLint prev;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, (GLsizei)t->w, (GLsizei)t->h);
    glClearColor(r, g, b, a);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
}

void mesh_target_destroy(MeshTarget *t)
{
    GPU_FWDV(mesh_gpu_target_destroy(t));
    if (!t) return;
    if (t->fbo) glDeleteFramebuffers(1, &t->fbo);
    if (t->depth) glDeleteRenderbuffers(1, &t->depth);
    if (t->tex) glDeleteTextures(1, &t->tex);
    free(t);
}

void mesh_target_begin(MeshTarget *t, f32 r, f32 g, f32 b)
{
    if (t) s_wire_target++;
    GPU_FWDV(mesh_gpu_target_begin(t, r, g, b));
    if (!t || !gfx_gl_active) return;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &t->prev_fbo);
    glGetIntegerv(GL_VIEWPORT, t->prev_vp);
    t->prev_scissor = glIsEnabled(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, (GLsizei)t->w, (GLsizei)t->h);
    mesh_clear_color(r, g, b);
    if (t->fl) {   // a capture target: cleared to transparent (coverage 0)
        glClearColor(r, g, b, 0.0F);
        glClear(GL_COLOR_BUFFER_BIT);
    }
}

void mesh_target_begin_load(MeshTarget *t)
{
    if (t) s_wire_target++;
    GPU_FWDV(mesh_gpu_target_begin_load(t));
    if (!t || !gfx_gl_active) return;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &t->prev_fbo);
    glGetIntegerv(GL_VIEWPORT, t->prev_vp);
    t->prev_scissor = glIsEnabled(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, (GLsizei)t->w, (GLsizei)t->h);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);   // (the colour stays)
}

void mesh_target_end(MeshTarget *t)
{
    if (t && s_wire_target > 0) s_wire_target--;
    GPU_FWDV(mesh_gpu_target_end(t));
    if (!t || !gfx_gl_active) return;
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)t->prev_fbo);
    glViewport(t->prev_vp[0], t->prev_vp[1], t->prev_vp[2], t->prev_vp[3]);
    if (t->prev_scissor) glEnable(GL_SCISSOR_TEST);
    else glDisable(GL_SCISSOR_TEST);   // (a mesh_viewport inside it enabled it)
}

uintptr_t mesh_target_native(const MeshTarget *t)
{
    if (!t) return 0;
#ifdef SM_GPU
    if (!gfx_gl_active) return mesh_gpu_target_native(t);
#endif
    return t->tex;
}

void mesh_target_size(const MeshTarget *t, u32 *w, u32 *h)
{
    *w = t ? t->w : 0;
    *h = t ? t->h : 0;
}

void mesh_set_texture_target(MeshGpu *g, s32 tex, const MeshTarget *t)
{
    GPU_FWDV(mesh_gpu_set_texture_target(g, tex, t));
    if (g && tex >= 0 && (u32)tex < g->ntex) g->tex_target[tex] = t ? t->tex : 0;
}

static f32 s_mask[2 * MESH_MASK_MAX];
static s32 s_nmask;

void mesh_viewport_mask(const f32 *xy, s32 n)
{
    GPU_FWDV(mesh_gpu_viewport_mask(xy, n));
    s_nmask = xy && n >= 3 && n <= MESH_MASK_MAX ? n : 0;
    if (s_nmask) memcpy(s_mask, xy, sizeof(f32) * 2 * (size_t)n);
}

// The mask's outside at the near plane (the depth range squeezed to 0), depth only: the ring between the polygon and a copy of it grown
// far past the viewport (x, y, w, h), drawn with the image program (its colour masked off).
static void mask_draw_gl(s32 x, s32 y, s32 w, s32 h)
{
    if (!s_m.img_prog || w <= 0 || h <= 0) return;
    f32 v[6 * MESH_MASK_MAX * 4], cx = 0.0F, cy = 0.0F;
    for (s32 k = 0; k < s_nmask; k++) cx += s_mask[2 * k], cy += s_mask[2 * k + 1];
    cx /= (f32)s_nmask, cy /= (f32)s_nmask;
    const f32 sx = 2.0F / (f32)w, sy = 2.0F / (f32)h, grow = 64.0F;
    s32 nv = 0;
    for (s32 k = 0; k < s_nmask; k++) {
        const f32 *p0 = &s_mask[2 * k], *p1 = &s_mask[2 * ((k + 1) % s_nmask)];
        const f32 q[4][2] = { { p0[0], p0[1] }, { p1[0], p1[1] }, { cx + (p1[0] - cx) * grow, cy + (p1[1] - cy) * grow },
                              { cx + (p0[0] - cx) * grow, cy + (p0[1] - cy) * grow } };
        static const s32 kIdx[6] = { 0, 1, 2, 0, 2, 3 };
        for (s32 i = 0; i < 6; i++, nv++)
            v[4 * nv] = (q[kIdx[i]][0] - (f32)x) * sx - 1.0F, v[4 * nv + 1] = (q[kIdx[i]][1] - (f32)y) * sy - 1.0F, v[4 * nv + 2] = v[4 * nv + 3] = 0.0F;
    }
    glBindBuffer(GL_ARRAY_BUFFER, s_m.img_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(f32) * 4 * (size_t)nv, v, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(s_m.img_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_m.white);
    glUniform1i(s_m.ui_tex, 0);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_TRUE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDepthRange(0.0, 0.0);
    glBindVertexArray(s_m.img_vao);
    glDrawArrays(GL_TRIANGLES, 0, nv);
    glBindVertexArray(0);
    glDepthRange(0.0, 1.0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthFunc(GL_LEQUAL);
    glUseProgram(0);
}

// mesh_clear_depth, then the viewport mask's wall (mesh_viewport_mask) under the current viewport and scissor: what draws next is cut to the polygon.
void mesh_clear_depth_masked(void)
{
    GPU_FWDV(mesh_gpu_clear_depth_masked());
    if (!gfx_gl_guard("mesh")) return;
    if (g_msh.suppress) return;
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    if (s_nmask) {
        GLint vp[4];
        glGetIntegerv(GL_VIEWPORT, vp);
        mask_draw_gl(vp[0], vp[1], vp[2], vp[3]);
    }
}

void mesh_viewport(s32 x, s32 y, s32 w, s32 h, bool clear_depth)
{
    GPU_FWDV(mesh_gpu_viewport(x, y, w, h, clear_depth));
    if (!gfx_gl_guard("mesh")) return;
    glViewport(x, y, w, h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, w, h);
    if (clear_depth) {
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);
        if (s_nmask) mask_draw_gl(x, y, w, h);
    }
}

void mesh_scissor(bool on, s32 x, s32 y, s32 w, s32 h)
{
    GPU_FWDV(mesh_gpu_scissor(on, x, y, w, h));
    if (!gfx_gl_guard("mesh")) return;
    if (!on) {
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, w > 0 ? w : 0, h > 0 ? h : 0);
}

void mesh_viewport_forget(void)
{
    GPU_FWDV(mesh_gpu_viewport_forget());
    if (!gfx_gl_active) return;
    glDisable(GL_SCISSOR_TEST);   // (the viewport: gfx_frame_begin's, the whole screen)
}

void mesh_viewport_get(s32 out[4])
{
    GPU_FWDV(mesh_gpu_viewport_get(out));
    GLint v[4] = { 0, 0, 0, 0 };
    if (!gfx_gl_active) {
        for (int i = 0; i < 4; i++) out[i] = 0;
        return;
    }
    glGetIntegerv(GL_VIEWPORT, v);
    for (int i = 0; i < 4; i++) out[i] = (s32)v[i];
}

void mesh_viewport_reset(u32 fb_w, u32 fb_h)
{
    GPU_FWDV(mesh_gpu_viewport_reset(fb_w, fb_h));
    if (!gfx_gl_guard("mesh")) return;
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, (GLsizei)fb_w, (GLsizei)fb_h);
}

MeshImage *mesh_image_upload(const RmImage *im, bool filter, bool repeat)
{
    GPU_FWD(mesh_gpu_image_upload(im, filter, repeat));
    if (!gfx_gl_guard("mesh")) return NULL;
    if (!im || !im->rgba || !im->w || !im->h) return NULL;
    MeshImage *m = calloc(1, sizeof *m);
    m->tex = upload_rgba(im->rgba, im->w, im->h);
    m->w = im->w;
    m->h = im->h;
    glBindTexture(GL_TEXTURE_2D, m->tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return m;
}

MeshImage *mesh_image_update(MeshImage *im, const u8 *rgba, u32 w, u32 h)
{
    GPU_FWD(mesh_gpu_image_update(im, rgba, w, h));
    if (!gfx_gl_active) return im;
    if (!rgba || !w || !h) return im;
    if (im && im->w == w && im->h == h) {
        glBindTexture(GL_TEXTURE_2D, im->tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glBindTexture(GL_TEXTURE_2D, 0);
        return im;
    }
    mesh_image_destroy(im);
    RmImage ri = { 0 };
    ri.rgba = (u8 *)rgba;
    ri.w = w;
    ri.h = h;
    return mesh_image_upload(&ri, true, false);
}

void mesh_image_destroy(MeshImage *im)
{
    GPU_FWDV(mesh_gpu_image_destroy(im));
    if (!im) return;
    glDeleteTextures(1, &im->tex);
    free(im);
}

u32 mesh_image_gl(const MeshImage *im) { return im ? im->tex : 0; }
uintptr_t mesh_blank_native(void)
{
#ifdef SM_GPU
    if (!gfx_gl_active) return mesh_gpu_blank_native();
#endif
    return 0;
}

uintptr_t mesh_image_native(const MeshImage *im)
{
    if (!im) return 0;
#ifdef SM_GPU
    if (!gfx_gl_active) return (uintptr_t)im->gt;
#endif
    return im->tex;
}

void mesh_image_size(const MeshImage *im, u32 *w, u32 *h)
{
    *w = im ? im->w : 0;
    *h = im ? im->h : 0;
}

void mesh_image_draw(const MeshImage *im, const f32 clip[4], const f32 uv[4], const f32 tint[4])
{
    GPU_FWDV(mesh_gpu_image_draw(im, clip, uv, tint));
    if (!im || !s_m.img_prog || g_msh.suppress) return;
    const f32 v[24] = {
        clip[0], clip[1], uv[0], uv[1], clip[2], clip[1], uv[2], uv[1], clip[2], clip[3], uv[2], uv[3],
        clip[0], clip[1], uv[0], uv[1], clip[2], clip[3], uv[2], uv[3], clip[0], clip[3], uv[0], uv[3],
    };
    glBindBuffer(GL_ARRAY_BUFFER, s_m.img_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof v, NULL, GL_DYNAMIC_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof v, v);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    gfx_gl_overlay_state();
    glUseProgram(s_m.img_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, im->tex);
    glUniform1i(s_m.ui_tex, 0);
    glUniform4fv(s_m.ui_tint, 1, tint);
    if (g_msh.image_over_depth) {   // every fragment at depth 1: it passes only where something drew (a smaller depth) and writes none
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GREATER);
        glDepthMask(GL_FALSE);
        glDepthRange(1.0, 1.0);
    }
    glBindVertexArray(s_m.img_vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    if (g_msh.image_over_depth) {
        glDepthRange(0.0, 1.0);
        glDepthMask(GL_TRUE);
        glDisable(GL_DEPTH_TEST);
    }
    glUseProgram(0);
}

// --- matrices (column-major) ---

void mesh_mat_mul(f32 *out, const f32 *a, const f32 *b)
{
    f32 r[16];
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++)
            r[c * 4 + rr] = a[0 * 4 + rr] * b[c * 4 + 0] + a[1 * 4 + rr] * b[c * 4 + 1] + a[2 * 4 + rr] * b[c * 4 + 2] +
                            a[3 * 4 + rr] * b[c * 4 + 3];
    memcpy(out, r, sizeof r);
}

void mesh_mat_frustum(f32 *m, f32 l, f32 r, f32 b, f32 t, f32 n, f32 f)
{
    memset(m, 0, 16 * sizeof *m);
    m[0] = 2.0F * n / (r - l);
    m[5] = 2.0F * n / (t - b);
    m[8] = (r + l) / (r - l);
    m[9] = (t + b) / (t - b);
    m[10] = -(f + n) / (f - n);
    m[11] = -1.0F;
    m[14] = -2.0F * f * n / (f - n);
}

void mesh_mat_perspective(f32 *m, f32 fovy_deg, f32 aspect, f32 n, f32 f)
{
    f32 t = n * tanf(fovy_deg * 0.5F * 3.14159265F / 180.0F);
    mesh_mat_frustum(m, -t * aspect, t * aspect, -t, t, n, f);
}

void mesh_mat_lookat(f32 *m, Vec3 eye, Vec3 at, Vec3 up)
{
    f32 fx = at.x - eye.x, fy = at.y - eye.y, fz = at.z - eye.z;
    f32 fl = sqrtf(fx * fx + fy * fy + fz * fz);
    fx /= fl, fy /= fl, fz /= fl;
    f32 sx = fy * up.z - fz * up.y, sy = fz * up.x - fx * up.z, sz = fx * up.y - fy * up.x;
    f32 sl = sqrtf(sx * sx + sy * sy + sz * sz);
    sx /= sl, sy /= sl, sz /= sl;
    f32 ux = sy * fz - sz * fy, uy = sz * fx - sx * fz, uz = sx * fy - sy * fx;
    memset(m, 0, 16 * sizeof *m);
    m[0] = sx, m[4] = sy, m[8] = sz;
    m[1] = ux, m[5] = uy, m[9] = uz;
    m[2] = -fx, m[6] = -fy, m[10] = -fz;
    m[12] = -(sx * eye.x + sy * eye.y + sz * eye.z);
    m[13] = -(ux * eye.x + uy * eye.y + uz * eye.z);
    m[14] = fx * eye.x + fy * eye.y + fz * eye.z;
    m[15] = 1.0F;
}
