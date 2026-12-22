/* render.c - native renderer for Kamui's output: PowerVR2 display lists (polygon / sprite headers and
 * vertices, as Kamui writes them into its vertex buffers) drawn with OpenGL 3.3 at a raised internal
 * resolution. Textures are decoded from texture memory (twiddled, VQ, paletted, mipmapped, strided). */
#include <SDL3/SDL.h>
uint64_t g_prof_render_ns, g_prof_tex_ns, g_prof_tris, g_prof_texups;   /* SEAMAN_PROFILE */
#include <math.h>
#include "hle.h"

/* ------------------------------------------------------------------ GL loader */
typedef unsigned int GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef float GLfloat;
typedef unsigned char GLboolean;
typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
#define GL_TRIANGLES 0x0004
#define GL_DEPTH_BUFFER_BIT 0x0100
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_NEVER 0x0200
#define GL_LESS 0x0201
#define GL_EQUAL 0x0202
#define GL_LEQUAL 0x0203
#define GL_GREATER 0x0204
#define GL_NOTEQUAL 0x0205
#define GL_GEQUAL 0x0206
#define GL_ALWAYS 0x0207
#define GL_ZERO 0
#define GL_ONE 1
#define GL_SRC_COLOR 0x0300
#define GL_ONE_MINUS_SRC_COLOR 0x0301
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_DST_ALPHA 0x0304
#define GL_ONE_MINUS_DST_ALPHA 0x0305
#define GL_DST_COLOR 0x0306
#define GL_ONE_MINUS_DST_COLOR 0x0307
#define GL_DEPTH_TEST 0x0B71
#define GL_BLEND 0x0BE2
#define GL_SCISSOR_TEST 0x0C11
#define GL_TEXTURE_2D 0x0DE1
#define GL_UNSIGNED_BYTE 0x1401
#define GL_FLOAT 0x1406
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_REPEAT 0x2901
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_MIRRORED_REPEAT 0x8370
#define GL_TEXTURE0 0x84C0
#define GL_ARRAY_BUFFER 0x8892
#define GL_STREAM_DRAW 0x88E0
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_RENDERBUFFER 0x8D41
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_PACK_ALIGNMENT 0x0D05
#define GL_COMPUTE_SHADER 0x91B9
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#define GL_R32UI 0x8236
#define GL_RED_INTEGER 0x8D94
#define GL_UNSIGNED_INT 0x1405
#define GL_READ_WRITE 0x88BA
#define GL_DYNAMIC_COPY 0x88EA
#define GL_STREAM_READ 0x88E1
#define GL_COPY_WRITE_BUFFER 0x8F37
#define GL_ALL_BARRIER_BITS 0xFFFFFFFFu

#define GLFUNCS(X) \
    X(void, glClear, (GLbitfield)) X(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, glClearDepth, (double)) X(void, glEnable, (GLenum)) X(void, glDisable, (GLenum)) \
    X(void, glBlendFunc, (GLenum, GLenum)) X(void, glDepthFunc, (GLenum)) X(void, glDepthMask, (GLboolean)) \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei)) X(void, glScissor, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, glDrawArrays, (GLenum, GLint, GLsizei)) X(void, glGenTextures, (GLsizei, GLuint*)) \
    X(void, glDeleteTextures, (GLsizei, const GLuint*)) X(void, glBindTexture, (GLenum, GLuint)) \
    X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
    X(void, glTexParameteri, (GLenum, GLenum, GLint)) X(void, glActiveTexture, (GLenum)) \
    X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)) \
    X(void, glPixelStorei, (GLenum, GLint)) \
    X(GLuint, glCreateShader, (GLenum)) X(void, glShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*)) \
    X(void, glCompileShader, (GLuint)) X(void, glGetShaderiv, (GLuint, GLenum, GLint*)) \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) X(GLuint, glCreateProgram, (void)) \
    X(void, glAttachShader, (GLuint, GLuint)) X(void, glLinkProgram, (GLuint)) X(void, glGetProgramiv, (GLuint, GLenum, GLint*)) X(void, glUseProgram, (GLuint)) \
    X(void, glBindAttribLocation, (GLuint, GLuint, const GLchar*)) \
    X(GLint, glGetUniformLocation, (GLuint, const GLchar*)) X(void, glUniform1i, (GLint, GLint)) \
    X(void, glUniform1f, (GLint, GLfloat)) X(void, glUniform1fv, (GLint, GLsizei, const GLfloat*)) X(void, glUniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, glGenVertexArrays, (GLsizei, GLuint*)) X(void, glBindVertexArray, (GLuint)) \
    X(void, glGenBuffers, (GLsizei, GLuint*)) X(void, glBindBuffer, (GLenum, GLuint)) \
    X(void, glBufferData, (GLenum, GLsizeiptr, const void*, GLenum)) \
    X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
    X(void, glEnableVertexAttribArray, (GLuint)) X(void, glGenFramebuffers, (GLsizei, GLuint*)) \
    X(void, glBindFramebuffer, (GLenum, GLuint)) X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(void, glGenRenderbuffers, (GLsizei, GLuint*)) X(void, glBindRenderbuffer, (GLenum, GLuint)) \
    X(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
    X(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
    X(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))

#define DECL(r, n, a) static r (APIENTRY *n) a;
#ifndef APIENTRY
#define APIENTRY __stdcall
#endif
GLFUNCS(DECL)
/* OpenGL 4.3, used for the per-pixel translucency sort when present */
#define GLFUNCS43(X) \
    X(void, glBindBufferBase, (GLenum, GLuint, GLuint)) X(void, glBufferSubData, (GLenum, ptrdiff_t, GLsizeiptr, const void*)) \
    X(void, glCopyBufferSubData, (GLenum, GLenum, ptrdiff_t, ptrdiff_t, GLsizeiptr)) \
    X(void, glGetBufferSubData, (GLenum, ptrdiff_t, GLsizeiptr, void*)) X(void, glUniform1ui, (GLint, GLuint)) \
    X(void, glBindImageTexture, (GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum)) \
    X(void, glMemoryBarrier, (GLbitfield)) X(void, glDispatchCompute, (GLuint, GLuint, GLuint)) \
    X(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))
GLFUNCS43(DECL)

static int gl_load(void) {
#define LOAD43(r, n, a) n = (r (APIENTRY *) a)SDL_GL_GetProcAddress(#n);
    GLFUNCS43(LOAD43)
#define LOAD(r, n, a) n = (r (APIENTRY *) a)SDL_GL_GetProcAddress(#n); if (!n) { LOG("[gl] missing %s\n", #n); return 0; }
    GLFUNCS(LOAD)
    return 1;
}

/* ------------------------------------------------------------------ display-list capture */
static uint8_t* ta_buf;
static uint32_t ta_len, ta_cap;
/* end-of-list interrupt bits for the lists that ended in the data received so far */
uint32_t g_ta_eol_bits;
static uint32_t scan_pos;          /* bytes of ta_buf already scanned for list ends */
static int scan_list = -1, scan_vsize = 32, scan_mode;   /* mode: 0 polygon, 1 sprite, 2 modifier volume */
static void ta_scan(void) {
    static const uint32_t eol_bit[8] = { 0x80, 0x100, 0x200, 0x400, 0x200000, 0, 0, 0 };
    while (scan_pos + 32 <= ta_len) {
        uint32_t pcw; memcpy(&pcw, ta_buf + scan_pos, 4);
        uint32_t type = pcw >> 29, step = 32;
        if (type == 0) { if (scan_list >= 0) g_ta_eol_bits |= eol_bit[scan_list & 7]; scan_list = -1; }
        else if (type == 4) {
            if (scan_list < 0) scan_list = (pcw >> 24) & 7;
            if (scan_list == 1 || scan_list == 3) scan_mode = 2;
            else {
                int col = (pcw >> 4) & 3, tex = (pcw >> 3) & 1, two = (pcw >> 6) & 1, off = (pcw >> 2) & 1;
                scan_mode = 0;
                if (col == 2 && ((off && !two) || two)) step = 64;
                scan_vsize = (tex && col == 1) ? 64 : 32;
                if (two) scan_vsize = (tex && col != 2 && col != 3) ? 64 : 32;
            }
        } else if (type == 5) { if (scan_list < 0) scan_list = (pcw >> 24) & 7; scan_mode = 1; }
        else if (type == 7) step = scan_mode == 0 ? scan_vsize : 64;
        if (scan_pos + step > ta_len) break;
        scan_pos += step;
    }
}
void ta_input(const uint8_t* data, uint32_t size) {
    if (ta_len + size > ta_cap) { ta_cap = (ta_len + size) * 2 + 65536; ta_buf = realloc(ta_buf, ta_cap); }
    memcpy(ta_buf + ta_len, data, size);
    ta_len += size;
    ta_scan();
}

/* ------------------------------------------------------------------ geometry */
typedef struct { float x, y, z, w, u, v; uint8_t col[4], off[4]; } vtx_t;   /* z = 1/w from the TA */
typedef struct { int list, tex, clip; uint32_t isp, tsp, tcw, pcw, ta_off; int first, count; int cx0, cy0, cx1, cy1; } batch_t;
static vtx_t* vb; static int nvb, capvb;
static batch_t* bt; static int nbt, capbt;
static vtx_t strip[64]; static int nstrip, strip_k;

static void push_vtx(const vtx_t* v) {
    if (nvb == capvb) { capvb = capvb ? capvb * 2 : 65536; vb = realloc(vb, capvb * sizeof *vb); }
    vb[nvb++] = *v;
}
static int cur_list; static uint32_t cur_isp, cur_tsp, cur_tcw, cur_pcw;
static uint32_t cur_ta_off;
static int clip_x0, clip_y0, clip_x1 = 640, clip_y1 = 480;   /* user tile clip, pixels */
static float face_col[4], face_off[4];
static void new_batch(void) {
    if (nbt && bt[nbt - 1].count == 0) { nbt--; }
    if (nbt == capbt) { capbt = capbt ? capbt * 2 : 4096; bt = realloc(bt, capbt * sizeof *bt); }
    batch_t* b = &bt[nbt++];
    b->list = cur_list; b->tex = (cur_pcw >> 3) & 1; b->isp = cur_isp; b->tsp = cur_tsp; b->tcw = cur_tcw; b->first = nvb; b->count = 0;
    b->pcw = cur_pcw; b->ta_off = cur_ta_off;
    b->clip = (cur_pcw >> 16) & 3;             /* 2: draw inside the user clip rectangle, 3: outside */
    b->cx0 = clip_x0; b->cy0 = clip_y0; b->cx1 = clip_x1; b->cy1 = clip_y1;
}
static void emit_tri(const vtx_t* a, const vtx_t* b, const vtx_t* c) {
    int cull = (cur_isp >> 27) & 3;
    if (cull >= 2) {
        float area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
        if (cull == 2 && area < 0) return;      /* counter-clockwise culled */
        if (cull == 3 && area > 0) return;      /* clockwise culled */
    }
    push_vtx(a); push_vtx(b); push_vtx(c);
    bt[nbt - 1].count += 3;
}
static void strip_vertex(const vtx_t* v, int end) {
    strip[nstrip < 2 ? nstrip : 2] = *v;
    if (nstrip >= 2) {
        if (strip_k & 1) emit_tri(&strip[1], &strip[0], &strip[2]);
        else emit_tri(&strip[0], &strip[1], &strip[2]);
        strip_k++;
        strip[0] = strip[1]; strip[1] = strip[2];
    } else nstrip++;
    if (end) { nstrip = 0; strip_k = 0; }
}
static inline float f32(const uint8_t* p, int o) { float f; memcpy(&f, p + o, 4); return f; }
static inline uint32_t u32(const uint8_t* p, int o) { uint32_t v; memcpy(&v, p + o, 4); return v; }
static inline uint8_t clamp8(float f) { return f <= 0 ? 0 : f >= 1 ? 255 : (uint8_t)(f * 255.0f + 0.5f); }
static void packed(uint8_t* out, uint32_t argb) { out[0] = argb >> 16; out[1] = argb >> 8; out[2] = argb; out[3] = argb >> 24; }
static void floatcol(uint8_t* out, const uint8_t* p, int o) {   /* A R G B floats */
    out[3] = clamp8(f32(p, o)); out[0] = clamp8(f32(p, o + 4)); out[1] = clamp8(f32(p, o + 8)); out[2] = clamp8(f32(p, o + 12));
}
static void intensity(uint8_t* out, float i, const float* face) {
    out[0] = clamp8(face[1] * i); out[1] = clamp8(face[2] * i); out[2] = clamp8(face[3] * i); out[3] = clamp8(face[0]);
}
static float uv16(uint32_t w, int hi) { uint32_t b = (hi ? (w >> 16) : (w & 0xFFFF)) << 16; float f; memcpy(&f, &b, 4); return f; }

static int vertex_size, vertex_kind;    /* current polygon's vertex layout */
static void parse_vertex(const uint8_t* p) {
    vtx_t v; memset(&v, 0, sizeof v);
    v.x = f32(p, 4); v.y = f32(p, 8); v.z = f32(p, 12);
    v.col[3] = 255;
    switch (vertex_kind) {
    case 0: packed(v.col, u32(p, 24)); break;
    case 1: floatcol(v.col, p, 16); break;
    case 2: intensity(v.col, f32(p, 24), face_col); break;
    case 3: v.u = f32(p, 16); v.v = f32(p, 20); packed(v.col, u32(p, 24)); packed(v.off, u32(p, 28)); break;
    case 4: v.u = uv16(u32(p, 16), 1); v.v = uv16(u32(p, 16), 0); packed(v.col, u32(p, 24)); packed(v.off, u32(p, 28)); break;
    case 5: v.u = f32(p, 16); v.v = f32(p, 20); floatcol(v.col, p, 32); floatcol(v.off, p, 48); break;
    case 6: v.u = uv16(u32(p, 16), 1); v.v = uv16(u32(p, 16), 0); floatcol(v.col, p, 32); floatcol(v.off, p, 48); break;
    case 7: v.u = f32(p, 16); v.v = f32(p, 20); intensity(v.col, f32(p, 24), face_col); intensity(v.off, f32(p, 28), face_off); break;
    case 8: v.u = uv16(u32(p, 16), 1); v.v = uv16(u32(p, 16), 0); intensity(v.col, f32(p, 24), face_col); intensity(v.off, f32(p, 28), face_off); break;
    }
    if (!(cur_tsp & (1u << 20))) v.col[3] = 255;      /* "use alpha" off */
    if (!(cur_pcw & 4)) memset(v.off, 0, 4);            /* no offset colour */
    strip_vertex(&v, (u32(p, 0) >> 28) & 1);
}
static uint32_t spr_col, spr_off;
static void parse_sprite(const uint8_t* p) {
    vtx_t a, b, c, d; memset(&a, 0, sizeof a);
    a.x = f32(p, 4); a.y = f32(p, 8); a.z = f32(p, 12);
    b = a; b.x = f32(p, 16); b.y = f32(p, 20); b.z = f32(p, 24);
    c = a; c.x = f32(p, 28); c.y = f32(p, 32); c.z = f32(p, 36);
    d = a; d.x = f32(p, 40); d.y = f32(p, 44);
    /* D's depth from the plane through A, B, C */
    float ab_x = b.x - a.x, ab_y = b.y - a.y, ac_x = c.x - a.x, ac_y = c.y - a.y;
    float det = ab_x * ac_y - ac_x * ab_y, dx = d.x - a.x, dy = d.y - a.y;
    float s = det != 0 ? (dx * ac_y - ac_x * dy) / det : 0, t = det != 0 ? (ab_x * dy - dx * ab_y) / det : 0;
    d.z = a.z + s * (b.z - a.z) + t * (c.z - a.z);
    if (cur_pcw & 8) {
        uint32_t au = u32(p, 52), bu = u32(p, 56), cu = u32(p, 60);
        a.u = uv16(au, 1); a.v = uv16(au, 0); b.u = uv16(bu, 1); b.v = uv16(bu, 0); c.u = uv16(cu, 1); c.v = uv16(cu, 0);
        d.u = a.u + s * 0 + (c.u - b.u); d.v = a.v + (c.v - b.v);
        d.u = a.u + c.u - b.u; d.v = a.v + c.v - b.v;
    }
    packed(a.col, spr_col); if (!(cur_tsp & (1u << 20))) a.col[3] = 255;
    if (cur_pcw & 4) packed(a.off, spr_off);
    memcpy(b.col, a.col, 4); memcpy(c.col, a.col, 4); memcpy(d.col, a.col, 4);
    memcpy(b.off, a.off, 4); memcpy(c.off, a.off, 4); memcpy(d.off, a.off, 4);
    uint32_t isp = cur_isp; cur_isp &= ~(3u << 27);      /* sprites are never culled */
    emit_tri(&a, &b, &c); emit_tri(&a, &c, &d);
    cur_isp = isp;
}

static void parse_lists(void) {
    nvb = 0; nbt = 0; nstrip = 0; strip_k = 0; cur_list = -1;
    clip_x0 = 0; clip_y0 = 0; clip_x1 = 640; clip_y1 = 480;
    int in_sprite = 0, in_modvol = 0;
    uint32_t i = 0;
    while (i + 32 <= ta_len) {
        const uint8_t* p = ta_buf + i;
        uint32_t pcw = u32(p, 0), type = pcw >> 29;
        switch (type) {
        case 0:                                     /* end of list */
            cur_list = -1; nstrip = 0; strip_k = 0; i += 32; break;
        case 1:                                     /* user tile clip: tile units of 32 pixels */
            clip_x0 = (u32(p, 16) & 63) * 32; clip_y0 = (u32(p, 20) & 31) * 32;
            clip_x1 = ((u32(p, 24) & 63) + 1) * 32; clip_y1 = ((u32(p, 28) & 31) + 1) * 32;
            i += 32; break;
        case 2: case 3: case 6: i += 32; break;     /* object list set, reserved */
        case 4: {                                   /* polygon or modifier volume header */
            if (cur_list < 0) cur_list = (pcw >> 24) & 7;
            if (cur_list == 1 || cur_list == 3) { in_modvol = 1; in_sprite = 0; i += 32; break; }
            in_modvol = 0; in_sprite = 0;
            cur_pcw = pcw; cur_isp = u32(p, 4); cur_tsp = u32(p, 8); cur_tcw = u32(p, 12); cur_ta_off = i;
            int col = (pcw >> 4) & 3, tex = (pcw >> 3) & 1, uv = pcw & 1, two = (pcw >> 6) & 1, off = (pcw >> 2) & 1;
            int hsize = 32;
            if (col == 2) {             /* intensity: with offset the face colours sit at +32/+48 (+16 is unused) */
                if (off && !two) { memcpy(face_col, p + 32, 16); memcpy(face_off, p + 48, 16); hsize = 64; }
                else memcpy(face_col, p + 16, 16);
                if (two) hsize = 64;
            }
            if (!tex) vertex_kind = col == 0 ? 0 : col == 1 ? 1 : col == 2 || col == 3 ? 2 : 0;
            else if (col == 1) vertex_kind = uv ? 6 : 5;
            else if (col == 2 || col == 3) vertex_kind = uv ? 8 : 7;
            else vertex_kind = uv ? 4 : 3;
            if (col == 3) memcpy(face_col, face_col, 16);          /* intensity mode 2: previous face colour */
            vertex_size = (tex && col == 1) ? 64 : 32;
            if (two) vertex_size = (tex && col != 2 && col != 3) ? 64 : 32;
            new_batch();
            nstrip = 0; strip_k = 0;
            i += hsize;
            break;
        }
        case 5:                                     /* sprite header */
            if (cur_list < 0) cur_list = (pcw >> 24) & 7;
            in_sprite = 1; in_modvol = 0;
            cur_pcw = pcw; cur_isp = u32(p, 4); cur_tsp = u32(p, 8); cur_tcw = u32(p, 12);
            spr_col = u32(p, 16); spr_off = u32(p, 20);
            new_batch();
            i += 32;
            break;
        case 7:                                     /* vertex */
            if (in_modvol) { i += 64; break; }
            if (in_sprite) { if (i + 64 <= ta_len) parse_sprite(p); i += 64; break; }
            if (nbt && i + vertex_size <= ta_len) parse_vertex(p);
            i += vertex_size;
            break;
        }
    }
}

/* ------------------------------------------------------------------ textures */
extern uint8_t g_vram[8u << 20];
extern volatile uint32_t g_vram_writes;
extern uint32_t g_km_regs[0x2000 / 4], g_km_palette[1024];
uint8_t vram_tex8(uint32_t off);
uint16_t vram_tex16(uint32_t off);

static inline uint32_t argb1555(uint16_t c) { uint32_t r = (c >> 10) & 31, g = (c >> 5) & 31, b = c & 31;
    return ((c & 0x8000) ? 0xFF000000u : 0) | ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2); }
static inline uint32_t rgb565(uint16_t c) { uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    return 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2); }
static inline uint32_t argb4444(uint16_t c) { uint32_t a = c >> 12, r = (c >> 8) & 15, g = (c >> 4) & 15, b = c & 15;
    return (a * 17u << 24) | (r * 17u << 16) | (g * 17u << 8) | (b * 17u); }
static uint32_t pal_color(uint32_t idx) {
    uint32_t e = g_km_palette[idx & 1023];
    switch (g_km_regs[0x108 / 4] & 3) {
    case 0: return argb1555((uint16_t)e);
    case 1: return rgb565((uint16_t)e);
    case 2: return argb4444((uint16_t)e);
    default: return e;
    }
}
static uint32_t pix16(int pf, uint16_t c) {
    switch (pf) { case 0: case 7: return argb1555(c); case 1: return rgb565(c); case 2: return argb4444(c); default: return 0xFF808080u; }
}
static uint32_t twiddle(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t mn = w < h ? w : h, r = 0, sh = 0;
    for (uint32_t bit = 1; bit < mn; bit <<= 1) {
        if (y & bit) r |= 1u << sh; sh++;
        if (x & bit) r |= 1u << sh; sh++;
    }
    return r + ((x / mn) + (y / mn)) * mn * mn;
}
static const uint32_t mip16[11] = { 0x6, 0x8, 0x10, 0x30, 0xB0, 0x2B0, 0xAB0, 0x2AB0, 0xAAB0, 0x2AAB0, 0xAAAB0 };
static const uint32_t mip8[11]  = { 0x3, 0x4, 0x8, 0x18, 0x58, 0x158, 0x558, 0x1558, 0x5558, 0x15558, 0x55558 };
static const uint32_t mip4[11]  = { 0x2, 0x2, 0x4, 0xC, 0x2C, 0xAC, 0x2AC, 0xAAC, 0x2AAC, 0xAAAC, 0x2AAAC };
static const uint32_t mipvq[11] = { 0x0, 0x1, 0x2, 0x6, 0x16, 0x56, 0x156, 0x556, 0x1556, 0x5556, 0x15556 };
static int lg2(uint32_t v) { int n = 0; while ((1u << n) < v) n++; return n; }

static void decode_texture(uint32_t tcw, uint32_t tsp, uint32_t* out, uint32_t w, uint32_t h) {
    uint32_t addr = (tcw & 0x1FFFFF) << 3;
    int pf = (tcw >> 27) & 7, vq = (tcw >> 30) & 1, mip = (tcw >> 31) & 1;
    int twid = !((tcw >> 26) & 1) || pf >= 5;
    if (pf >= 5) twid = 1;
    if (vq) {
        uint32_t book = addr, idx = addr + 2048 + (mip ? mipvq[lg2(w)] : 0);
        for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
            uint32_t i = vram_tex8(idx + twiddle(x >> 1, y >> 1, w >> 1, h >> 1));
            uint32_t sub = ((x & 1) << 1) | (y & 1);
            out[y * w + x] = pix16(pf, vram_tex16(book + i * 8 + sub * 2));
        }
        return;
    }
    if (pf == 5 || pf == 6) {                       /* paletted (always twiddled) */
        uint32_t sel = (tcw >> 21) & 0x3F;
        if (pf == 5) {
            uint32_t base = addr + (mip ? mip4[lg2(w)] : 0), pal = sel << 4;
            for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
                uint32_t t = twiddle(x, y, w, h);
                uint32_t b = vram_tex8(base + (t >> 1));
                out[y * w + x] = pal_color(pal + ((t & 1) ? (b >> 4) : (b & 15)));
            }
        } else {
            uint32_t base = addr + (mip ? mip8[lg2(w)] : 0), pal = (sel >> 4) << 8;
            for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++)
                out[y * w + x] = pal_color(pal + vram_tex8(base + twiddle(x, y, w, h)));
        }
        return;
    }
    if (twid) {
        uint32_t base = addr + (mip ? mip16[lg2(w)] : 0);
        for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++)
            out[y * w + x] = pix16(pf, vram_tex16(base + twiddle(x, y, w, h) * 2));
        return;
    }
    uint32_t stride = ((tcw >> 25) & 1) ? (g_km_regs[0xE4 / 4] & 31) * 32 : w;
    if (!stride) stride = w;
    if (pf == 3) {                                  /* YUV422 */
        for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x += 2) {
            uint32_t a = vram_tex16(addr + (y * stride + x) * 2), b = vram_tex16(addr + (y * stride + x + 1) * 2);
            int U = (a & 0xFF) - 128, Y0 = a >> 8, V = (b & 0xFF) - 128, Y1 = b >> 8;
            for (int k = 0; k < 2; k++) {
                int Y = k ? Y1 : Y0;
                int R = Y + (int)(1.375f * V), G = Y - (int)(0.34375f * U + 0.6875f * V), B = Y + (int)(1.71875f * U);
                R = R < 0 ? 0 : R > 255 ? 255 : R; G = G < 0 ? 0 : G > 255 ? 255 : G; B = B < 0 ? 0 : B > 255 ? 255 : B;
                out[y * w + x + k] = 0xFF000000u | (R << 16) | (G << 8) | B;
            }
        }
        return;
    }
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++)
        out[y * w + x] = pix16(pf, vram_tex16(addr + (y * stride + x) * 2));
}

/* texture cache: 32768 entries, up to 8 probes per key, least recently used one replaced. An entry is
 * re-checked only when video memory pages it covers (or the palette, for paletted formats) changed;
 * then its contents hash decides whether it really needs decoding again. */
typedef struct { uint32_t tcw, tsp, stamp, pagesig, palgen, used; uint64_t hash; GLuint id; } texent_t;
#define TEXC 32768
static texent_t tex_cache[TEXC];
static uint32_t frame_no;
extern uint32_t g_vram_page_gen[2048], g_pal_gen;
static uint32_t tex_bytes(uint32_t tcw, uint32_t w, uint32_t h) {
    uint32_t pf = (tcw >> 27) & 7, bytes = w * h * 2;
    if (pf == 5) bytes = w * h / 2; else if (pf == 6) bytes = w * h;
    if ((tcw >> 30) & 1) bytes = 2048 + w * h / 4;
    if ((tcw >> 31) & 1) bytes += bytes / 3 + 16;
    return bytes;
}
static uint64_t hash_texture(uint32_t tcw, uint32_t w, uint32_t h) {
    uint32_t addr = (tcw & 0x1FFFFF) << 3, pf = (tcw >> 27) & 7, bytes = tex_bytes(tcw, w, h);
    uint64_t hsh = 1469598103934665603ull;
    for (uint32_t i = 0; i < bytes; i += 4) { uint32_t v = vram_tex16(addr + i) | ((uint32_t)vram_tex16(addr + i + 2) << 16); hsh = (hsh ^ v) * 1099511628211ull; }
    if (pf == 5 || pf == 6) for (int i = 0; i < 1024; i++) hsh = (hsh ^ g_km_palette[i]) * 1099511628211ull;
    return hsh;
}
static uint32_t page_sig(uint32_t tcw, uint32_t w, uint32_t h) {
    uint32_t addr = ((tcw & 0x1FFFFF) << 3) & 0x7FFFFF, end = addr + tex_bytes(tcw, w, h) - 1, sig = 0;
    for (uint32_t p = addr >> 12; p <= (end >> 12) && p < 2048; p++) sig = sig * 31u + g_vram_page_gen[p];
    return sig;
}
static GLuint get_texture(uint32_t tcw, uint32_t tsp) {
    uint32_t w = 8u << ((tsp >> 3) & 7), h = 8u << (tsp & 7), sz = tsp & 0x3F;
    int pal = ((tcw >> 27) & 7) == 5 || ((tcw >> 27) & 7) == 6;
    uint32_t key = (tcw * 2654435761u) ^ (sz * 40503u);
    texent_t* e = 0; texent_t* victim = 0;
    for (int k = 0; k < 8; k++) {
        texent_t* t = &tex_cache[(key + k) & (TEXC - 1)];
        if (t->id && t->tcw == tcw && (t->tsp & 0x3F) == sz) { e = t; break; }
        if (!victim || !t->id || (victim->id && t->used < victim->used)) victim = t;
    }
    if (e) {
        e->used = frame_no;
        if (e->stamp == g_vram_writes && (!pal || e->palgen == g_pal_gen)) return e->id;
        uint32_t sig = page_sig(tcw, w, h);
        e->stamp = g_vram_writes;
        if (sig == e->pagesig && (!pal || e->palgen == g_pal_gen)) return e->id;
        e->pagesig = sig; e->palgen = g_pal_gen;
        uint64_t hsh = hash_texture(tcw, w, h);
        if (hsh == e->hash) return e->id;
        e->hash = hsh;
    } else {
        e = victim;
        if (!e->id) glGenTextures(1, &e->id);
        e->tcw = tcw; e->tsp = tsp; e->stamp = g_vram_writes; e->pagesig = page_sig(tcw, w, h); e->palgen = g_pal_gen;
        e->hash = hash_texture(tcw, w, h); e->used = frame_no;
    }
    static uint32_t* pix; static uint32_t cap;
    if (w * h > cap) { cap = w * h; pix = realloc(pix, cap * 4); }
    uint64_t tt0 = SDL_GetTicksNS(); g_prof_texups++;
    decode_texture(tcw, tsp, pix, w, h);
    for (uint32_t i = 0; i < w * h; i++) {            /* ARGB -> RGBA bytes */
        uint32_t c = pix[i];
        pix[i] = (c & 0xFF00FF00u) | ((c >> 16) & 0xFF) | ((c & 0xFF) << 16);
    }
    if (getenv("SEAMAN_TEXDUMP")) {           /* raw RGBA of every decoded texture */
        char path[200]; snprintf(path, sizeof path, "shots/tex_%08X_%08X_%ux%u.rgba", tcw, tsp, w, h);
        FILE* f = fopen(path, "wb"); if (f) { fwrite(pix, 4, w * h, f); fclose(f); }
    }
    glBindTexture(GL_TEXTURE_2D, e->id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pix);
    g_prof_tex_ns += SDL_GetTicksNS() - tt0;
    return e->id;
}

/* ------------------------------------------------------------------ GL drawing */
static GLuint prog, prog_list, prog_resolve, vao, vbo, fbo, fbo_tex, fbo_depth;
/* uniform places for both drawing programs: [0] normal, [1] collecting see-through layers */
static int up;
static struct { GLint u_tex, u_textured, u_shade, u_ignore_ta, u_pt, u_ptref, u_scale, u_fogmode, u_fogdens, u_fogcol, u_fogvcol, u_fogtab; } U[2];
#define u_tex U[up].u_tex
#define u_textured U[up].u_textured
#define u_shade U[up].u_shade
#define u_ignore_ta U[up].u_ignore_ta
#define u_pt U[up].u_pt
#define u_ptref U[up].u_ptref
#define u_scale U[up].u_scale
#define u_fogmode U[up].u_fogmode
#define u_fogdens U[up].u_fogdens
#define u_fogcol U[up].u_fogcol
#define u_fogvcol U[up].u_fogvcol
#define u_fogtab U[up].u_fogtab
static int iw = 640, ih = 480, rscale = 2;

static const char* vs_src =
    "#version 330 core\n"
    "layout(location=0) in vec3 p; layout(location=1) in vec2 uv; layout(location=2) in vec4 c; layout(location=3) in vec4 o;\n"
    "out vec2 v_uv; out vec4 v_c; out vec4 v_o; noperspective out float v_iw;\n"
    "void main() {\n"
    "  float iw = max(p.z, 1e-7); float w = 1.0 / iw;\n"
    "  float d = 1.0 - 2.0 * (iw / (iw + 1.0));\n"
    "  gl_Position = vec4((p.x / 320.0 - 1.0) * w, (1.0 - p.y / 240.0) * w, d * w, w);\n"
    "  v_uv = uv; v_c = c; v_o = o; v_iw = iw;\n"
    "}\n";
/* PowerVR fog: table fog indexes a 128-entry table by a pseudo-log of 1/w times FOG_DENSITY;
 * each entry holds two 8-bit fog amounts (segment start in the high byte, end in the low byte) */
#define FS_BODY \
    "in vec2 v_uv; in vec4 v_c; in vec4 v_o; noperspective in float v_iw;\n" \
    "uniform sampler2D tex; uniform int textured, shade, ignore_ta, pt; uniform float ptref;\n" \
    "uniform int fogmode; uniform float fogdens; uniform vec4 fogcol, fogvcol; uniform float fogtab[256];\n" \
    "float fog_coef() {\n" \
    "  float z = clamp(v_iw * fogdens, 1.0, 255.9999);\n" \
    "  float e = floor(log2(z));\n" \
    "  float m = z * 16.0 / exp2(e) - 16.0;\n" \
    "  int i = clamp(int(floor(m)) + int(e) * 16, 0, 127);\n" \
    "  return mix(fogtab[i * 2], fogtab[i * 2 + 1], m - floor(m));\n" \
    "}\n" \
    "void main() {\n" \
    "  vec4 col = v_c;\n" \
    "  if (textured != 0) {\n" \
    "    vec4 t = texture(tex, v_uv); if (ignore_ta != 0) t.a = 1.0;\n" \
    "    if (shade == 0) col = vec4(t.rgb, t.a);\n" \
    "    else if (shade == 1) col = vec4(t.rgb * v_c.rgb, t.a);\n" \
    "    else if (shade == 2) col = vec4(mix(v_c.rgb, t.rgb, t.a), v_c.a);\n" \
    "    else col = t * v_c;\n" \
    "    col.rgb += v_o.rgb;\n" \
    "  }\n" \
    "  if (fogmode == 0) col.rgb = mix(col.rgb, fogcol.rgb, fog_coef());\n" \
    "  else if (fogmode == 1) col.rgb = mix(col.rgb, fogvcol.rgb, v_o.a);\n" \
    "  else if (fogmode == 3) col = vec4(fogcol.rgb, fog_coef());\n" \
    "  if (pt != 0) { if (col.a < ptref) discard; col.a = 1.0; }\n" \
    ""
static const char* fs_src = "#version 330 core\nout vec4 f;\n" FS_BODY "  f = col;\n}\n";

/* See-through surfaces. The PowerVR sorts them itself, pixel by pixel (the game leaves Kamui's auto sort
 * on), so layers that overlap or cross blend correctly. Here every see-through fragment nearer than the
 * solid picture is kept in a list per pixel; a compute pass then blends each list far to near, equal
 * depths in the order sent. Without OpenGL 4.3 whole triangles are sorted instead (draw_list). */
static const char* fs_list_src =
    "#version 430 core\nlayout(early_fragment_tests) in;\n"
    "struct node { uint next, col, z, key; };\n"
    "layout(std430, binding = 0) coherent buffer B { uint count, pad0, pad1, pad2; node n[]; };\n"
    "layout(binding = 0, r32ui) coherent uniform uimage2D head;\n"
    "uniform uint cap, base, blend;\n"
    FS_BODY
    "  if (blend == 37u && col.a <= 0.0) return;\n"          /* source alpha / one minus source alpha: invisible */
    "  uint k = atomicAdd(count, 1u);\n"
    "  if (k >= cap) return;\n"
    "  n[k].col = packUnorm4x8(clamp(col, 0.0, 1.0)); n[k].z = floatBitsToUint(v_iw);\n"
    "  n[k].key = ((base + uint(gl_PrimitiveID)) << 6) | blend;\n"
    "  n[k].next = imageAtomicExchange(head, ivec2(gl_FragCoord.xy), k);\n"
    "}\n";
static const char* cs_resolve_src =
    "#version 430 core\nlayout(local_size_x = 8, local_size_y = 8) in;\n"
    "struct node { uint next, col, z, key; };\n"
    "layout(std430, binding = 0) readonly buffer B { uint count, pad0, pad1, pad2; node n[]; };\n"
    "layout(binding = 0, r32ui) uniform uimage2D head;\n"
    "layout(binding = 1, rgba8) uniform image2D pic;\n"
    "vec4 factor(uint m, vec4 other, vec4 s, vec4 d) {\n"
    "  if (m == 0u) return vec4(0); if (m == 1u) return vec4(1);\n"
    "  if (m == 2u) return other; if (m == 3u) return 1.0 - other;\n"
    "  if (m == 4u) return vec4(s.a); if (m == 5u) return vec4(1.0 - s.a);\n"
    "  if (m == 6u) return vec4(d.a); return vec4(1.0 - d.a);\n"
    "}\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(p, imageSize(head)))) return;\n"
    "  uint k = imageLoad(head, p).r;\n"
    "  if (k == 0xFFFFFFFFu) return;\n"
    "  imageStore(head, p, uvec4(0xFFFFFFFFu));\n"
    "  const int MAXL = 64; uint id[MAXL]; float z[MAXL]; uint key[MAXL]; int c = 0;\n"
    "  while (k != 0xFFFFFFFFu) {\n"                          /* insertion sort, farthest first */
    "    float kz = uintBitsToFloat(n[k].z); uint kk = n[k].key;\n"
    "    int i;\n"
    "    if (c == MAXL) {\n"                                  /* full: the farthest layer falls out */
    "      if (kz < z[0] || (kz == z[0] && kk < key[0])) { k = n[k].next; continue; }\n"
    "      i = 0; while (i + 1 < c && (z[i + 1] < kz || (z[i + 1] == kz && key[i + 1] < kk))) { id[i] = id[i + 1]; z[i] = z[i + 1]; key[i] = key[i + 1]; i++; }\n"
    "    } else {\n"
    "      i = c++; while (i > 0 && (z[i - 1] > kz || (z[i - 1] == kz && key[i - 1] > kk))) { id[i] = id[i - 1]; z[i] = z[i - 1]; key[i] = key[i - 1]; i--; }\n"
    "    }\n"
    "    id[i] = k; z[i] = kz; key[i] = kk; k = n[k].next;\n"
    "  }\n"
    "  vec4 d = imageLoad(pic, p);\n"
    "  for (int i = 0; i < c; i++) {\n"
    "    vec4 s = unpackUnorm4x8(n[id[i]].col); uint b = key[i] & 63u;\n"
    "    d = clamp(s * factor(b >> 3, d, s, d) + d * factor(b & 7u, s, s, d), 0.0, 1.0);\n"
    "  }\n"
    "  imageStore(pic, p, d);\n"
    "}\n";

static GLuint compile(GLenum t, const char* src) {
    GLuint s = glCreateShader(t);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; glGetShaderInfoLog(s, sizeof log, NULL, log); LOG("[gl] shader: %s\n", log); }
    return s;
}

static int gl_ready;
static void find_uniforms(GLuint pr) {
    u_tex = glGetUniformLocation(pr, "tex"); u_textured = glGetUniformLocation(pr, "textured");
    u_shade = glGetUniformLocation(pr, "shade"); u_ignore_ta = glGetUniformLocation(pr, "ignore_ta");
    u_pt = glGetUniformLocation(pr, "pt"); u_ptref = glGetUniformLocation(pr, "ptref");
    u_fogmode = glGetUniformLocation(pr, "fogmode"); u_fogdens = glGetUniformLocation(pr, "fogdens");
    u_fogcol = glGetUniformLocation(pr, "fogcol"); u_fogvcol = glGetUniformLocation(pr, "fogvcol");
    u_fogtab = glGetUniformLocation(pr, "fogtab");
}
static GLuint link(GLuint a, GLuint b) {
    GLuint p = glCreateProgram();
    if (a) glAttachShader(p, a);
    if (b) glAttachShader(p, b);
    glLinkProgram(p);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) LOG("[gl] program did not link\n");
    return ok ? p : 0;
}
static int oit;                        /* 1 = per-pixel sort in use */
static GLuint head_tex, node_buf, node_cap, count_buf[4]; static GLint u_cap, u_base, u_blend;
static void node_alloc(GLuint n) {
    node_cap = n;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, node_buf);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 16 + (GLsizeiptr)n * 16, NULL, GL_DYNAMIC_COPY);
}
static void oit_init(void) {
    const char* e = getenv("SEAMAN_OIT");
    if (e && !atoi(e)) return;
#define HAVE(r, n, a) if (!n) return;
    GLFUNCS43(HAVE)
    int maj = 0, min = 0; SDL_GL_GetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, &maj); SDL_GL_GetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, &min);
    if (maj * 10 + min < 43) { LOG("[render] OpenGL %d.%d: see-through surfaces sorted per triangle\n", maj, min); return; }
    prog_list = link(compile(GL_VERTEX_SHADER, vs_src), compile(GL_FRAGMENT_SHADER, fs_list_src));
    prog_resolve = link(compile(GL_COMPUTE_SHADER, cs_resolve_src), 0);
    if (!prog_list || !prog_resolve) return;
    glUseProgram(prog_list);
    up = 1; find_uniforms(prog_list); glUniform1i(u_tex, 0); up = 0;
    u_cap = glGetUniformLocation(prog_list, "cap"); u_base = glGetUniformLocation(prog_list, "base"); u_blend = glGetUniformLocation(prog_list, "blend");
    uint32_t* none = malloc((size_t)iw * ih * 4); memset(none, 0xFF, (size_t)iw * ih * 4);
    glGenTextures(1, &head_tex); glBindTexture(GL_TEXTURE_2D, head_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, iw, ih, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, none);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    free(none);
    glGenBuffers(1, &node_buf); node_alloc((GLuint)(iw * ih) * 8 > 16u << 20 ? 16u << 20 : (GLuint)(iw * ih) * 8);
    glGenBuffers(4, count_buf);
    for (int i = 0; i < 4; i++) { uint32_t z = 0; glBindBuffer(GL_COPY_WRITE_BUFFER, count_buf[i]); glBufferData(GL_COPY_WRITE_BUFFER, 4, &z, GL_STREAM_READ); }
    glUseProgram(prog);
    oit = 1;
    LOG("[render] see-through surfaces sorted per pixel\n");
}
void render_init(void) {
    if (!gl_load()) return;
    const char* sc = getenv("SEAMAN_SCALE");
    if (sc) rscale = atoi(sc) < 1 ? 1 : atoi(sc) > 8 ? 8 : atoi(sc);
    prog = glCreateProgram();
    glAttachShader(prog, compile(GL_VERTEX_SHADER, vs_src));
    glAttachShader(prog, compile(GL_FRAGMENT_SHADER, fs_src));
    glLinkProgram(prog);
    glUseProgram(prog);
    find_uniforms(prog);
    glUniform1i(u_tex, 0);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glVertexAttribPointer(0, 3, GL_FLOAT, 0, sizeof(vtx_t), (void*)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, 0, sizeof(vtx_t), (void*)offsetof(vtx_t, u));
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, 1, sizeof(vtx_t), (void*)offsetof(vtx_t, col));
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, 1, sizeof(vtx_t), (void*)offsetof(vtx_t, off));
    for (int i = 0; i < 4; i++) glEnableVertexAttribArray(i);
    iw = 640 * rscale; ih = 480 * rscale;
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenTextures(1, &fbo_tex); glBindTexture(GL_TEXTURE_2D, fbo_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, iw, ih, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fbo_tex, 0);
    glGenRenderbuffers(1, &fbo_depth); glBindRenderbuffer(GL_RENDERBUFFER, fbo_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, iw, ih);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, fbo_depth);
    oit_init();
    gl_ready = 1;
    LOG("[render] OpenGL ready, internal %dx%d\n", iw, ih);
}

static GLenum blend_src(uint32_t m) {
    static const GLenum t[8] = { GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA };
    return t[m & 7];
}
static GLenum blend_dst(uint32_t m) {
    static const GLenum t[8] = { GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA };
    return t[m & 7];
}
/* PowerVR compares 1/w (bigger = nearer); our depth falls as 1/w grows, so the comparisons flip */
static const GLenum depth_fn[8] = { GL_NEVER, GL_GREATER, GL_EQUAL, GL_GEQUAL, GL_LESS, GL_NOTEQUAL, GL_LEQUAL, GL_ALWAYS };

/* translucent list in auto-sort mode: tested against the opaque depth only, no depth writes,
 * drawn back to front (by each batch's mean 1/w; the hardware sorts per pixel) */
static float batch_depth(const batch_t* b) {
    double sum = 0; for (int i = b->first; i < b->first + b->count; i++) sum += vb[i].z;
    return b->count ? (float)(sum / b->count) : 0;
}
static int fog_on = 1;
static int test_zoom;
static int* order; static float* order_z;
static int cmp_depth(const void* a, const void* b) {
    float za = order_z[*(const int*)a], zb = order_z[*(const int*)b];
    if (za < zb) return -1; if (za > zb) return 1;
    return *(const int*)a - *(const int*)b;          /* stable: submission order */
}
static void set_state(const batch_t* b, int list) {
    uint32_t isp = b->isp, tsp = b->tsp, tcw = b->tcw;
    int textured = b->tex;
    glDepthFunc(depth_fn[(isp >> 29) & 7]);
    glDepthMask(list == 2 ? 0 : !((isp >> 26) & 1));
    if (list == 2) {
        glEnable(GL_BLEND);
        glBlendFunc(blend_src(tsp >> 29), blend_dst(tsp >> 26));
    } else glDisable(GL_BLEND);
    glUniform1i(u_pt, list == 4);
    glUniform1f(u_ptref, (g_km_regs[0x11C / 4] & 0xFF) / 255.0f);
    glUniform1i(u_textured, textured);
    glUniform1i(u_fogmode, fog_on ? (int)((tsp >> 22) & 3) : 2);
    if (textured) {
        glUniform1i(u_shade, (tsp >> 6) & 3);
        glUniform1i(u_ignore_ta, (tsp >> 19) & 1);
        glBindTexture(GL_TEXTURE_2D, get_texture(tcw, tsp));
        int filt = (tsp >> 13) & 3;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filt ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filt ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (tsp >> 16) & 1 ? GL_CLAMP_TO_EDGE : (tsp >> 18) & 1 ? GL_MIRRORED_REPEAT : GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (tsp >> 15) & 1 ? GL_CLAMP_TO_EDGE : (tsp >> 17) & 1 ? GL_MIRRORED_REPEAT : GL_REPEAT);
    }
    if (b->clip == 2 && !test_zoom) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(b->cx0 * rscale, (480 - b->cy1) * rscale, (b->cx1 - b->cx0) * rscale, (b->cy1 - b->cy0) * rscale);
    } else glDisable(GL_SCISSOR_TEST);
}

/* translucent list in auto-sort mode: the hardware sorts per pixel; like Flycast we sort per
 * triangle by its farthest point (smallest 1/w), stable, and draw back to front without depth writes */
typedef struct { float z; int batch, first; } tri_key_t;
static int cmp_tri(const void* a, const void* b) {
    const tri_key_t* x = a; const tri_key_t* y = b;
    if (x->z < y->z) return -1; if (x->z > y->z) return 1;
    return x->first - y->first;
}
static void set_fog(void);
static void resolve(void) {
    glUseProgram(prog_resolve);
    glBindImageTexture(1, fbo_tex, 0, 0, 0, GL_READ_WRITE, GL_RGBA8);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    glDispatchCompute((iw + 7) / 8, (ih + 7) / 8, 1);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
}
static void draw_sorted(void) {
    static unsigned turn;
    uint32_t used = 0;
    /* how many layers a picture needed is read a few pictures later: waiting for it costs 7 ms */
    glBindBuffer(GL_COPY_WRITE_BUFFER, count_buf[turn & 3]);
    glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, 4, &used);
    if (used > node_cap && node_cap < 1u << 26) {
        node_alloc(used + used / 2 > 1u << 26 ? 1u << 26 : used + used / 2);
        LOG("[render] see-through layer store grown to %u\n", node_cap);
    }
    glBindImageTexture(0, head_tex, 0, 0, 0, GL_READ_WRITE, GL_R32UI);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, node_buf);
    used = 0;
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 4, &used);
    glUseProgram(prog_list); up = 1;
    set_fog();
    glUniform1ui(u_cap, node_cap);
    glColorMask(0, 0, 0, 0);
    for (int k = 0; k < nbt; k++) {
        batch_t* b = &bt[k];
        if (b->list != 2 || !b->count) continue;
        set_state(b, 2);
        glDisable(GL_BLEND);
        glUniform1ui(u_base, b->first / 3); glUniform1ui(u_blend, b->tsp >> 26);
        glDrawArrays(GL_TRIANGLES, b->first, b->count);
    }
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    up = 0;
    resolve();
    glBindBuffer(GL_COPY_WRITE_BUFFER, count_buf[turn++ & 3]);
    glCopyBufferSubData(GL_SHADER_STORAGE_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, 4);
    glUseProgram(prog);
}
static void draw_list(int list) {
    if (list == 2 && oit) { draw_sorted(); return; }
    if (list != 2) {
        for (int k = 0; k < nbt; k++) {
            batch_t* b = &bt[k];
            if (b->list != list || !b->count) continue;
            set_state(b, list);
            glDrawArrays(GL_TRIANGLES, b->first, b->count);
        }
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    static tri_key_t* keys; static int capk;
    int nk = 0;
    for (int k = 0; k < nbt; k++) {
        batch_t* b = &bt[k];
        if (b->list != 2 || !b->count) continue;
        for (int i = b->first; i + 2 < b->first + b->count; i += 3) {
            if (nk == capk) { capk = capk ? capk * 2 : 8192; keys = realloc(keys, capk * sizeof *keys); }
            float z = vb[i].z; if (vb[i + 1].z < z) z = vb[i + 1].z; if (vb[i + 2].z < z) z = vb[i + 2].z;
            keys[nk].z = z; keys[nk].batch = k; keys[nk].first = i; nk++;
        }
    }
    qsort(keys, nk, sizeof *keys, cmp_tri);
    int cur = -1;
    for (int j = 0; j < nk; ) {
        int run = 1;            /* consecutive triangles of one batch, adjacent in the vertex buffer */
        while (j + run < nk && keys[j + run].batch == keys[j].batch && keys[j + run].first == keys[j].first + run * 3) run++;
        if (keys[j].batch != cur) { cur = keys[j].batch; set_state(&bt[cur], 2); }
        glDrawArrays(GL_TRIANGLES, keys[j].first, run * 3);
        j += run;
    }
    glDisable(GL_SCISSOR_TEST);
}

static void set_fog(void) {        /* FOG_COL_RAM, FOG_COL_VERT, FOG_DENSITY and the fog table from the register window */
    static int init; if (!init) { init = 1; const char* e = getenv("SEAMAN_FOG"); if (e && atoi(e) == 0) fog_on = 0; }
    uint32_t cr = g_km_regs[0xB0 / 4], cv = g_km_regs[0xB4 / 4], dn = g_km_regs[0xB8 / 4];
    glUniform4f(u_fogcol, ((cr >> 16) & 255) / 255.0f, ((cr >> 8) & 255) / 255.0f, (cr & 255) / 255.0f, 1);
    glUniform4f(u_fogvcol, ((cv >> 16) & 255) / 255.0f, ((cv >> 8) & 255) / 255.0f, (cv & 255) / 255.0f, 1);
    glUniform1f(u_fogdens, (float)(((dn >> 8) & 255) / 128.0 * ldexp(1.0, (int8_t)(dn & 255))));
    float tab[256];
    for (int i = 0; i < 128; i++) { uint32_t e = g_km_regs[0x200 / 4 + i]; tab[i * 2] = ((e >> 8) & 255) / 255.0f; tab[i * 2 + 1] = (e & 255) / 255.0f; }
    glUniform1fv(u_fogtab, 256, tab);
}
static int frame_ready;
/* the game started a render (Kamui wrote STARTRENDER): draw what it sent since the last one */
static void ta_render_body(void);
void ta_render(void) {
    uint64_t t0 = SDL_GetTicksNS();
    ta_render_body();
    g_prof_render_ns += SDL_GetTicksNS() - t0;
}
static void ta_render_body(void) {
    if (!gl_ready) { ta_len = 0; return; }
    parse_lists();
    g_prof_tris += nvb / 3;
    frame_no++;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, iw, ih);
    uint32_t bg = g_km_regs[0x40 / 4];                 /* border colour as a stand-in background */
    (void)bg;
    glClearColor(0, 0, 0, 1);
    glClearDepth(1.0);
    glDepthMask(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glUseProgram(prog);
    glBindVertexArray(vao);
    {   /* SEAMAN_TESTZOOM=x,y,scale: enlarge the picture around a point (test pictures only) */
        static int zi, zon; static float zx, zy, zs;
        if (!zi) { zi = 1; const char* z = getenv("SEAMAN_TESTZOOM"); zon = z && sscanf(z, "%f,%f,%f", &zx, &zy, &zs) == 3; }
        const char* fo = getenv("SEAMAN_TESTFOLLOW");              /* texture word (hex): keep that part centred */
        if (zon && fo) for (int k = 0; k < nbt; k++) if (bt[k].tex && bt[k].count && bt[k].tcw == strtoul(fo, NULL, 16)) {
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
            for (int i = bt[k].first; i < bt[k].first + bt[k].count; i++) { float x = vb[i].x, y = vb[i].y; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
            zx = (x0 + x1) / 2; zy = (y0 + y1) / 2; break;
        }
        if (zon) for (int i = 0; i < nvb; i++) { vb[i].x = (vb[i].x - zx) * zs + 320; vb[i].y = (vb[i].y - zy) * zs + 240; }
        test_zoom = zon;
    }
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nvb * sizeof(vtx_t), vb, GL_STREAM_DRAW);
    glActiveTexture(GL_TEXTURE0);
    set_fog();
    draw_list(0); draw_list(4); draw_list(2);
    {   /* SEAMAN_BATCHDUMP=frame: every batch with its words and screen box */
        const char* bd = getenv("SEAMAN_BATCHDUMP");
        if (bd && (uint32_t)atol(bd) == frame_no) {
            FILE* f = fopen("batches.txt", "w");
            for (int k = 0; k < nbt; k++) {
                batch_t* b = &bt[k]; float x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
                for (int i = b->first; i < b->first + b->count; i++) { if (vb[i].x < x0) x0 = vb[i].x; if (vb[i].x > x1) x1 = vb[i].x; if (vb[i].y < y0) y0 = vb[i].y; if (vb[i].y > y1) y1 = vb[i].y; }
                fprintf(f, "%3d list %d tex %d isp %08X tsp %08X tcw %08X pf %u n %4d box %4.0f,%4.0f-%4.0f,%4.0f col %02X%02X%02X%02X pcw %08X @%X z %g\n", k, b->list, b->tex, b->isp, b->tsp, b->tcw, (b->tcw >> 27) & 7,
                        b->count, x0, y0, x1, y1, b->count ? vb[b->first].col[3] : 0, b->count ? vb[b->first].col[0] : 0, b->count ? vb[b->first].col[1] : 0, b->count ? vb[b->first].col[2] : 0, b->pcw, b->ta_off, b->count ? vb[b->first].z : 0);
            }
            {   /* every vertex as sent: batch, x, y, 1/w, u, v, colour, offset colour */
                FILE* g = fopen("verts.txt", "w");
                if (g) { for (int k = 0; k < nbt; k++) for (int i = bt[k].first; i < bt[k].first + bt[k].count; i++) fprintf(g, "%d %.3f %.3f %.9g %.4f %.4f %02X%02X%02X%02X %02X%02X%02X%02X\n", k, vb[i].x, vb[i].y, vb[i].z, vb[i].u, vb[i].v, vb[i].col[3], vb[i].col[0], vb[i].col[1], vb[i].col[2], vb[i].off[3], vb[i].off[0], vb[i].off[1], vb[i].off[2]); fclose(g); }
            }
            {   /* raw TA words of the first batches that use odd vertex formats */
                FILE* g = fopen("ta_raw.bin", "wb"); if (g) { fwrite(ta_buf, 1, ta_len, g); fclose(g); }
            }
            { uint32_t rb = 0xA5000000u + (g_km_regs[0x2C / 4] & 0x7FFFFF); fprintf(f, "autosort off flag %u\n", RD32(0x8C4A9D70u));
              for (int i = 0; i < 24; i++) fprintf(f, "%08X%s", RD32(rb + i * 4), i % 6 == 5 ? "\n" : " "); }
            fprintf(f, "ISP_FEED_CFG %08X REGION_BASE %08X FPU_PARAM_CFG %08X\n", g_km_regs[0x98 / 4], g_km_regs[0x2C / 4], g_km_regs[0x7C / 4]);
            fprintf(f, "regs: FOG_COL_RAM %08X FOG_COL_VERT %08X FOG_DENSITY %08X FOG_CLAMP %08X/%08X BGPLANE %08X ISP_BACKGND_D %08X\n",
                    g_km_regs[0xB0 / 4], g_km_regs[0xB4 / 4], g_km_regs[0xB8 / 4], g_km_regs[0xBC / 4], g_km_regs[0xC0 / 4], g_km_regs[0x8C / 4], g_km_regs[0x88 / 4]);
            fprintf(f, "fog table:"); for (int i = 0; i < 128; i++) fprintf(f, " %04X", g_km_regs[(0x200 / 4) + i] & 0xFFFF); fprintf(f, "\n");
            fclose(f);
        }
    }
    glDisable(GL_BLEND);
    frame_ready = 1;
    static int logged;
    if (logged < 5) { logged++; LOG("[render] frame %u: %u bytes of lists, %d batches, %d vertices\n", frame_no, ta_len, nbt, nvb); }
    ta_len = 0; scan_pos = 0; scan_list = -1;
}

/* screenshot of the internal picture (SEAMAN_SHOT=frame,frame,...) as BMP */
static void shot(void) {
    const char* s = getenv("SEAMAN_SHOT");
    const char* r = getenv("SEAMAN_SHOT_RANGE");          /* first,last,step */
    int hit = 0;
    if (r) { unsigned a = 0, b = 0, st = 1; sscanf(r, "%u,%u,%u", &a, &b, &st); if (!st) st = 1; hit = frame_no >= a && frame_no <= b && (frame_no - a) % st == 0; }
    if (!hit && s) {
        char want[32]; snprintf(want, sizeof want, ",%u,", frame_no);
        static char list[8192]; snprintf(list, sizeof list, ",%s,", s);
        hit = strstr(list, want) != 0;
    }
    if (!hit) return;
    uint8_t* px = malloc((size_t)iw * ih * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, iw, ih, GL_RGBA, GL_UNSIGNED_BYTE, px);
    char path[600]; snprintf(path, sizeof path, "shots/frame_%05u.bmp", frame_no);
    FILE* f = fopen(path, "wb");
    if (f) {
        uint32_t rowb = iw * 3, pad = (4 - rowb % 4) % 4, size = 54 + (rowb + pad) * ih;
        uint8_t h[54] = { 'B', 'M' };
        memcpy(h + 2, &size, 4); h[10] = 54; h[14] = 40; memcpy(h + 18, &iw, 4); memcpy(h + 22, &ih, 4);
        h[26] = 1; h[28] = 24;
        fwrite(h, 1, 54, f);
        for (int y = 0; y < ih; y++) {
            for (int x = 0; x < iw; x++) { uint8_t* q = px + (y * iw + x) * 4; uint8_t bgr[3] = { q[2], q[1], q[0] }; fwrite(bgr, 1, 3, f); }
            fwrite("\0\0\0", 1, pad, f);
        }
        fclose(f);
        LOG("[render] wrote %s\n", path);
    }
    free(px);
}

/* present the last rendered picture in the window (4:3, letterboxed) */
void render_present(int win_w, int win_h) {
    if (!gl_ready) return;
    if (frame_ready) { shot(); frame_ready = 0; }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glViewport(0, 0, win_w, win_h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    int w = win_w, h = win_w * 3 / 4;
    if (h > win_h) { h = win_h; w = win_h * 4 / 3; }
    int x = (win_w - w) / 2, y = (win_h - h) / 2;
    glBlitFramebuffer(0, 0, iw, ih, x, y, x + w, y + h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
