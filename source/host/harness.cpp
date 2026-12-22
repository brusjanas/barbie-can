// The preview's stand-in for the base: the engine's own source (barbiecan.cpp, unchanged) with the base's helpers it
// calls, painting into a 480 x 224 picture of sixteen bits as the unit's canvas is. Built for wasm32 (addresses of
// four bytes, as the header asks) by host/build.sh; used by the node tests and by the web preview.
#define OP1F_HOST 1
#include "../barbiecan.cpp"
#include "host_font.h"

extern "C" {
void* memset(void* d, int c, unsigned long n) { unsigned char* p = (unsigned char*)d; while (n--) *p++ = (unsigned char)c; return d; }
void* memcpy(void* d, const void* s, unsigned long n) { unsigned char* p = (unsigned char*)d; const unsigned char* q = (const unsigned char*)s; while (n--) *p++ = *q++; return d; }
}

extern "C" const Op1fCard op1f_card_barbie_can = {};

static unsigned short fb[480 * 224];
static int params[8] = {80, 0, 55, 0, 30, 0, 20, 40};
static int mores[12] = {1, 1, 60, 0, 0, 0, 50, 1, 20, 0, 0, 0};
static int log_count;

extern "C" void op1f_log(int, const char*, int, const char*, ...) { ++log_count; }
extern "C" int op1f_page_stand_in(const Op1fCard*, unsigned, void*) { return 1; }
extern "C" unsigned op1f_riding(const Op1fCard*, unsigned) { return 1u; }
extern "C" int op1f_param_heard(const Op1fCard*, unsigned, unsigned, unsigned i, int* out) { if (i >= 8) return -1; *out = params[i]; return 0; }
extern "C" int op1f_param_get(const Op1fCard*, unsigned, unsigned, unsigned i, int* out) { if (i >= 8) return -1; *out = params[i]; return 0; }
extern "C" int op1f_param_set(const Op1fCard*, unsigned, unsigned, unsigned i, int v) { static const int lo[8] = {0, 0, 0, 0, 0, 0, 0, -100}; if (i >= 8) return -1; params[i] = v < lo[i] ? lo[i] : v > 100 ? 100 : v; return 0; }
extern "C" int op1f_more_heard(const Op1fCard*, unsigned, unsigned, unsigned i, int* out) { if (i >= 12) return -1; *out = mores[i]; return 0; }
extern "C" int op1f_more_get(const Op1fCard*, unsigned, unsigned, unsigned i, int* out) { if (i >= 12) return -1; *out = mores[i]; return 0; }
extern "C" int op1f_more_set(const Op1fCard*, unsigned, unsigned, unsigned i, int v) { if (i >= 12) return -1; mores[i] = v; return 0; }

static inline void put(int x, int y, unsigned c) { if ((unsigned)x < 480u && (unsigned)y < 224u) fb[y * 480 + x] = (unsigned short)c; }
extern "C" void op1f_paint_box(void*, int x, int y, int w, int h, unsigned c) {
    for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) put(x + i, y + j, c);
}
extern "C" void op1f_paint_line(void*, int x0, int y0, int x1, int y1, int width, unsigned c) {
    if (width < 1 || width > 16) return;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0, sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    int half = (width - 1) >> 1;
    for (;;) {
        op1f_paint_box(0, x0 - half, y0 - half, width, width, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
extern "C" void op1f_paint_mask(void*, int x, int y, int w, int h, const unsigned char* cover, int stride, unsigned c) {
    if (w <= 0 || h <= 0 || w > 480 || h > 480 || !cover) return;
    int cr = (c >> 11) & 31, cg = (c >> 5) & 63, cb = c & 31;
    for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) {
        int px = x + i, py = y + j;
        if ((unsigned)px >= 480u || (unsigned)py >= 224u) continue;
        int a = cover[j * stride + i]; if (!a) continue;
        int wgt = a + (a >> 7);
        unsigned p = fb[py * 480 + px];
        int r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
        r += ((cr - r) * wgt) >> 8; g += ((cg - g) * wgt) >> 8; b += ((cb - b) * wgt) >> 8;
        fb[py * 480 + px] = (unsigned short)((r << 11) | (g << 5) | b);
    }
}
extern "C" int op1f_paint_text(void*, int x, int y, const char* text, unsigned c, int scale) {
    if (!text || !text[0] || scale < 1 || scale > 8) return 0;
    int n = 0;
    for (; text[n] && n < 128; ++n) {
        const unsigned char* g = HOST_FONT[(unsigned char)text[n] & 127];
        for (int r = 0; r < 7; ++r) for (int col = 0; col < 5; ++col)
            if (g[r] & (16 >> col)) op1f_paint_box(0, x + (n * 6 + col) * scale, y + r * scale, scale, scale, c);
    }
    return (6 * n - 1) * scale;
}
extern "C" void op1f_paint_block(void*, int x, int y, int w, int h, const unsigned short* px, int stride, int key) {
    if (!px || w <= 0 || h <= 0) return;
    for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) { unsigned c = px[j * stride + i]; if ((int)c != key) put(x + i, y + j, c); }
}

// ---------------------------------------------------------------- what the tests and the page call

static unsigned char voice_mem[VOICES][VOICE_BYTES] __attribute__((aligned(4)));
static int out[256];
static Op1fVoiceBlockMore block;

extern "C" void hb_set_param(int i, int v) { if (i >= 0 && i < 8) params[i] = v; }
extern "C" void hb_set_more(int i, int v) { if (i >= 0 && i < 12) mores[i] = v; }
extern "C" int hb_get_param(int i) { return i >= 0 && i < 8 ? params[i] : 0; }
extern "C" int hb_get_more(int i) { return i >= 0 && i < 12 ? mores[i] : 0; }
extern "C" int* hb_out() { return out; }
extern "C" unsigned short* hb_fb() { return fb; }

// One voice's block, as the base hands it: values, pitch step, velocity (0..127), events.
extern "C" int* hb_render(int voice, unsigned step, int velocity, unsigned events) {
    block.block.bytes = 60; block.block.slot = 0; block.block.voice = (unsigned)voice; block.block.frames = 128;
    block.block.rate = 88200; block.block.out = out; block.block.values = params; block.block.step = step;
    block.block.velocity = velocity << 24; block.block.events = events; block.block.period = 0; block.block.playing = 0;
    block.block.state = voice_mem[voice]; block.more = mores; block.more_count = 12;
    barbiecan_render(&block.block);
    return out;
}

extern "C" unsigned short* hb_frame(unsigned ms, unsigned frame, unsigned shift) {
    for (int i = 0; i < 480 * 224; ++i) fb[i] = 0;
    static int shown;
    if (!shown) { barbiecan_shown(0, OP1F_SHOWN_UP); shown = 1; }
    Op1fFrame f;
    f.bytes = 40; f.frame = frame; f.ms = ms; f.mode = 0; f.screen = 0; f.shift = shift; f.popup = 0;
    f.page = &op1f_card_barbie_can; f.disk = 0; f.canvas = fb;
    barbiecan_frame(&f);
    return fb;
}

// A key or a knob, as the base hands it to the input function (what: 1 down, 3 up, 4 turn).
extern "C" int hb_input(unsigned what, unsigned key, int turn, unsigned shift) {
    Op1fInput e;
    e.bytes = 40; e.what = what; e.key = key; e.turn = turn; e.mode = 0; e.screen = 0; e.shift = shift; e.mine = 1;
    e.record = 0; e.thread = 1;
    return barbiecan_input(&e);
}

// The cost estimate's yardstick (open-xy's method): a table oscillator through a one-pole low-pass, 128 samples a block,
// about 9 Blackfin instructions a sample. bench.mjs times it beside hb_render.
static int ref_table[256], ref_out[128];
extern "C" int hb_reference(int blocks) {
    if (!ref_table[1]) for (int i = 0; i < 256; ++i) ref_table[i] = (i < 128 ? i : 255 - i) * 16777216 - 1073741824;
    static unsigned phase; static int low; int sink = 0;
    for (int b = 0; b < blocks; ++b) {
        for (int i = 0; i < 128; ++i) { phase += 42852281u; low += (ref_table[phase >> 24] - low) >> 4; ref_out[i] = low; }
        sink += ref_out[b & 127];
    }
    return sink;
}
extern "C" unsigned hb_snags() { return snags_heard; }
extern "C" int hb_dip() { return tape_dip; }
extern "C" unsigned hb_drops() { return drops_heard; }
