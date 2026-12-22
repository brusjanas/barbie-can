// barbie can: a six-voice synth engine after a 1982 polysynth with one DCO a voice, its high-pass filter, its
// four-pole filter and its chorus (I, II, I+II), and four ways to break it: a wave folder, phase distortion, a stereo
// CMOS-like drive and barbi (vintage, drops, snags and dice), for the OP-1 Field through open-field (level 9,
// 10 and base 65's more values). The T1 page is the owner's sculpture, a tower a page, that each page's knobs take apart.
//
// What the owner meets: `barbie can` in the unit's engine list (shift and T1 on a synth sound). The unit keeps the
// voices, the play modes, glide, the amplitude envelope (T2), velocity, the effect and the LFOs; this engine renders
// one voice's sound from its values and pitch.
//
// Three pages of four knobs, shown as tabs at the bottom; the blue knob's click steps between them.
//   page            blue        ochre        grey         red
//   brut            osc         sub          filter       hpf          the unit's knobs 1-4
//    with shift     pwm         noise        res          env          the unit's knobs 5-8
//   force           phase       fold         cmos         pan          more values
//   barbi           vintage     drops        snags        dice         more values
//   click           page        -            env shape    chorus
//                                            pluck/med/   off/I/II/I+II
//                                            long/hold
//   range (16' 8' 4') is a more value with no knob: the unit's own octave does the same.
//   help key        a page of notes on all of it (again to close)
//
// The sound of one voice: a DCO (a PolyBLEP saw, or with `phase` a cosine whose phase is bent, and a pulse whose
// width is `pwm`, `osc` turning from the pulse to the saw), folded back on itself (`fold`, swept by the filter envelope
// too), a square one octave down, noise; into a one-pole high-pass (`hpf`), into four one-pole stages with resonant
// feedback through a soft limit (`filter`, `res`; `env` sweeps it with the voice's own filter envelope, whose shape
// the grey click picks), into the chorus (a bucket-brigade line read at two taps, left and right, swept by a
// triangle in opposite phase), into `cmos` (each side its own uneven limit). Each note its own place left to right.
// barbi: `vintage` makes each voice its own (pitch, filter, pulse) and lets the pitch wander, `snags` catch it, `drops`
// let a voice fall away for a moment, `dice` give each note its own envelope times;
// lets a voice drop away for a moment. Two channels out.
//
// Rules of the audio thread (docs/level-9.md): `render` calls nothing, divides by nothing that is not a power of two,
// multiplies no 64-bit numbers, uses no floating point and writes every word of `out`. The frame function paints.
// Compiled for the unit, and with OP1F_HOST for the tests and the web preview (wasm32: addresses of four bytes).

#include "build_r6e_card.h"
#include "barbiecan_tables.h"
#include "barbiecan_towers.h"

typedef unsigned int u32;

extern "C" const Op1fCard op1f_card_barbie_can OP1F_NAMED("op1f_card_barbie_can");

enum { FRAMES = 128, HALF = 64, VOICES = 6, ASK = 0, FRAME_LEVEL_4 = 40, BLOCK_LEVEL_9 = 52, INPUT_LEVEL_4 = 40, TICK = 8 };
enum { OSC = 0, SUB = 1, FREQ = 2, HPF = 3, PWM = 4, NOISE = 5, RES = 6, ENV = 7, VALUES = 8 };   // the knobs
enum { SHAPE = 0, CHORUS = 1, KYBD = 2, FOLD = 3, PHASE = 4, CMOS = 5, PAN = 6, RANGE = 7,
       VINTAGE = 8, DROPS = 9, SNAGS = 10, DICE = 11, MORE = 12 };   // more values
enum { CH_LEN = 512, CH_MASK = CH_LEN - 1, CH_FADE = 2048 };
enum { KEY_HELP = 0, KEY_CLICK0 = 54, KNOBS = 4 };

// ---------------------------------------------------------------- small arithmetic, no division, no 64 bits

static inline int mulq15(int a, int g) { return (a >> 15) * g + (((a & 0x7fff) * g) >> 15); }   // a x g/32768, g 0..32767
static inline int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// 1.5v - 0.5v^3 held to -1..1, in Q15: a soft limit that reaches full scale with a flat top.
static inline int soft(int v) {
    v = clamp(v, -32768, 32767);
    int v3 = (((v * v) >> 15) * v) >> 15;
    return v + (v >> 1) - (v3 >> 1);
}
// v - 4/27 v^3 held to -1.5..1.5, in Q15: slope 1 at rest (the filter's loop gain stays the knob's), full scale at the top.
static inline int soft1(int v) {
    v = clamp(v, -49152, 49152);
    int h = v >> 1;
    int h3 = (((h * h) >> 15) * h) >> 15;                  // v^3 / 8
    return v - ((h3 * 38836) >> 15);                       // v - 32/27 (v/2)^3
}
// soft with its knee at +-2.0 (Q15): reaches +-65536.
static inline int soft2(int v) { return soft(v >> 1) << 1; }

// n / d by shifts and subtractions (both below 2^31).
static u32 udiv(u32 n, u32 d) {
    if (d == 0) return 0xffffffffu;
    u32 q = 0, r = 0;
    for (int b = 31; b >= 0; --b) {
        r = (r << 1) | ((n >> b) & 1u);
        if (r >= d) { r -= d; q |= 1u << b; }
    }
    return q;
}

// 2^30 / d for d in 2^14..2^15-1: the quotient's upper 15 bits are known to be zero, so only 17 steps.
static u32 udiv30(u32 d) {
    u32 q = 0, r = 1u << 13;
    for (int b = 0; b < 17; ++b) { r <<= 1; q <<= 1; if (r >= d) { r -= d; q |= 1u; } }
    return q;
}

// Where the top bit of x stands, 0..31 (0 for 0).
static int top_bit(u32 x) {
    int n = 0;
    if (x >> 16) { x >>= 16; n += 16; }
    if (x >> 8) { x >>= 8; n += 8; }
    if (x >> 4) { x >>= 4; n += 4; }
    if (x >> 2) { x >>= 2; n += 2; }
    if (x >> 1) { n += 1; }
    return n;
}

// log2 of a phase step in filter index units (88 an octave).
static int step_index(u32 step) {
    if (step < 64u) return 0;
    int t = top_bit(step);
    u32 f = (step >> (t - 5)) & 31u;
    return t * CUT_PER_OCT + LOG_FRAC[f];
}

// A triangle of a phase, Q15, -32768..32766.
static int tri(u32 phase) {
    int t = (int)(phase >> 16);
    return (t < 32768 ? t : 65535 - t) * 2 - 32768;
}

// ---------------------------------------------------------------- one voice

struct Voice {
    u32 phase, lcg, sub_up, sounding, stage, w;
    int env, hp, s1, s2, s3, s4, last_l, last_r;
    int ch_mode, ch_mix;                                   // the chorus mode sounding, and how much of it (Q15)
    int pan;                                               // this note's place, -16384 (left) .. 16384 (right)
    int wander, wander_to;                                 // barbi: the pitch's slow wander, cents x 256
    int r_att, r_dec, r_rel;                               // this note's dice for the filter envelope's times, -128..127
    int a_att, a_rel;                                      // and for its level's own slower start and sooner end, 0..255
    int amp;                                               // that level (Q15)
    int dc_l, dc_r;                                        // cmos: each side's offset, taken out (Q30)
    int cm_lp[2], cm_a[2], cm_b[2];                        // cmos, each side: its top roll-off (cm_a, cm_b unused)
    int pre[4], post_l[4], post_r[4];                     // the chorus line's input poles (Q30), each side's last wet sample
    short buf[CH_LEN + 2];                                 // the chorus's bucket brigade, Q15, at 44,100 Hz; buf[CH_LEN] is buf[0] again
};
enum { VOICE_BYTES = 1664 };
static_assert(sizeof(Voice) <= VOICE_BYTES, "the voice fits the memory the recipe asks");

// What the page reads of the voices: single words only (docs/level-9.md).
static volatile u32 seen_env[VOICES], seen_block[VOICES], seen_step[VOICES];
static volatile u32 block_clock, blocks_mixed;                // blocks begun, and those whose voices came in another order than 0..5
static u32 block_voices = 63u, last_voice, block_mixed;       // the voices this block has had, a bit each (all: the first begins one); the last; whether counted
static volatile u32 snags_heard, drops_heard, dropping;   // snags and drops begun, and whether a drop is on now
// The tape's snags and drops, as in rphljng's genloss (its numbers and rules, MIT: ../CREDITS.md): they befall the whole sound
// at once, decided by the first voice of each block. A snag: the pitch falls within 6 ms, stays down and is back within 6,
// 19 to 29 ms in all, by 21 to 38 % when full; every other one has another 30 to 120 ms on, so they come in rows. A drop: the sound falls away for 50 to 190 ms.
static u32 tape_clock, tape_rnd = 0x2545f491u;
static int tape_snag_left, tape_snag_length, tape_snag_again, tape_snag_step, tape_dip, tape_drop_left, tape_drop_side;
static int tape_drop_gl = 32767, tape_drop_gr = 32767, tape_drop_from_l = 32767, tape_drop_from_r = 32767;

// Chorus. I as the KR-106 project measured the hardware (github.com/kayrockscreenprinting/ultramaster_kr106): a
// triangle at 0.514 Hz swinging +-2.13 ms about 3.30 ms. II as Andy Harman's junox has it
// (github.com/pendragon-andyh/junox; KR-106 marks its own II unverified): a triangle at 0.863 Hz, 1.54..5.15 ms. I+II
// is I and II at once, each with its own triangle (as TAL-U-NO-LX and junologue-chorus do it), not the hardware's
// shallow fast mode, which sounds like a tremolo here. The taps move in opposite phase, left and right. Dry 0.863 and
// wet 1.257 at the summer (KR-106, here both x 0.55); each wet path a little louder at its short delays. Only numbers
// are taken. Rates are phase a block (128 frames of 88,200 Hz), depths and centres samples at 44,100 Hz (Q16); the
// tables' fourth entries are unused (I+II reads I's and II's).
static const u32 CH_RATE[4] = {0u, 3203792u, 5379130u, 0u};
static const int CH_DEPTH[4] = {0, 6155993, 5216698, 0};
static const int CH_CENTRE[4] = {9537454, 9537454, 9681961, 9537454};
// Barbi: each of the six voices a little its own, as the cards of an old polysynth are (and as the newest of the
// old five-voice polysynths does it with its own vintage knob): the filter a few steps off (88 a octave), the pulse a
// little wider or narrower, the pitch a few cents off, the filter envelope a little faster or slower; listed as at
// barbi 50, twice that at 100.
static const int VAR_CUT[VOICES] = {0, 10, -8, 6, -12, 4};
static const int VAR_PWM[VOICES] = {0, 4, -4, 2, -6, 6};
static const int VAR_PITCH[VOICES] = {0, 4, -3, 2, -5, 3};     // at 100: up to +-10 cents
static const int CH_GAIN_MOD[4] = {0, 2621, 2215, 0};          // Q15: 0.08 at I, in proportion to depth at II; none at I+II
enum { CH_DRY = 15550, CH_WET = 22650, CH_PRE_G = 26840 };   // CH_PRE_G: two poles at 12 kHz, together -3 dB at 7.7 kHz                     // Q15: 0.863 and 1.257 (KR-106), x 0.55
static const u32 REF_STEP = 12739000u;                        // C4 at 88,200 Hz: where kybd turns about
// The knob's curve for snags, at 0, 10 .. 100 (genloss's numbers, but from 80 up to a quarter
// more often, the owner's wish): the first of a row, so many in 2^24 a block (0.08 a second at 10, 0.75 at 100; twice
// that with the ones that follow), and how much of a full one each is (Q15).
static const short SNAG_CHANCE[12] = {0, 1948, 3896, 5844, 7548, 9252, 10713, 11931, 12904, 15960, 18261, 18261};
static const short SNAG_DEEP[12] = {0, 8192, 11469, 14746, 18022, 21299, 24576, 28672, 32767, 32767, 32767, 32767};
static inline int along(const short* curve, int v) {           // the curve at v, 0..100, a line between its points
    int i = (v * 205) >> 11, a = curve[i];
    return a + (((curve[i + 1] - a) * (v - i * 10) * 205) >> 11);
}

// PolyBLEP of a jump at rel == 0 (Q15, for a jump of 2): just past it, and just before it.
static inline int edge_past(u32 rel, u32 sh, u32 inv) {
    int r = (int)((((rel >> sh) & 0x7fffu) * inv) >> 15);
    return r + r - ((r * r) >> 15) - 32768;
}
static inline int edge_before(u32 left, u32 sh, u32 inv) {
    int r = (int)((((left >> sh) & 0x7fffu) * inv) >> 15);
    return ((r * r) >> 15) - r - r + 32768;
}

// The sample loop multiplies only 16-bit numbers (one cycle on the unit; a 32-bit multiply takes several): both
// operands must lie in -32768..32767 where m16 is used.
#if defined(__bfin__)
static inline int m16(int a, int b) {                         // the unit's own 16 x 16 multiply: the compiler would not
    int r;                                                     // always choose it for a variable held in a word
    __asm__("%0 = %1.L * %2.L (IS);" : "=d"(r) : "d"(a), "d"(b));
    return r;
}
#else
static inline int m16(int a, int b) { return (int)(short)a * (int)(short)b; }
#endif
// More of the unit's own instructions, one each: 16-bit fractions, saturation, and two 16-bit values in one word (the
// right side in the high half, the left in the low), so one instruction works on both sides. The plain C beside each
// gives the same bits; the host build runs that.
#if defined(__bfin__)
#define ONE2(name, text) static inline int name(int a, int b) { int r; __asm__(text : "=d"(r) : "d"(a), "d"(b)); return r; }
#define ONE1(name, text) static inline int name(int a) { int r; __asm__(text : "=d"(r) : "d"(a)); return r; }
ONE2(f_ll, "%0 = %1.L * %2.L;")                              // 2ab, held to 32 bits
ONE2(f_hl, "%0 = %1.H * %2.L;")
ONE2(f_lh, "%0 = %1.L * %2.H;")
ONE2(f_hh, "%0 = %1.H * %2.H;")
ONE2(m_hl, "%0 = %1.H * %2.L (IS);")                         // ab
ONE2(add_s, "%0 = %1 + %2 (S);")
ONE2(sub_s, "%0 = %1 - %2 (S);")
ONE2(p_mul, "%0.H = %1.H * %2.H, %0.L = %1.L * %2.L (T);")   // each half ab >> 15
ONE2(p_add, "%0 = %1 +|+ %2;")
ONE2(p_sub, "%0 = %1 -|- %2;")
ONE2(p_add_s, "%0 = %1 +|+ %2 (S);")
ONE2(p_hh, "%0 = PACK(%1.H, %2.H);")
ONE2(p_ll, "%0 = PACK(%1.L, %2.L);")
ONE1(p_half, "%0 = %1 >>> 1 (V);")
ONE1(p_abs, "%0 = ABS %1 (V);")
ONE1(abs_s, "%0 = ABS %1;")
ONE1(p_twice, "%0 = %1 << 1 (V,S);")
template <int N> static inline int shl_s(int a) { int r; __asm__("%0 = %1 << %2 (S);" : "=d"(r) : "d"(a), "i"(N)); return r; }
#else
static inline int held(long long v) { return v > 2147483647LL ? 2147483647 : v < -2147483648LL ? (int)(-2147483647 - 1) : (int)v; }
static inline int h16(int v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }
static inline int lo(int a) { return (int)(short)a; }
static inline int hi(int a) { return a >> 16; }
static inline int two(int h, int l) { return (int)(((u32)h << 16) | ((u32)l & 0xffffu)); }
static inline int f_ll(int a, int b) { return held(2LL * lo(a) * lo(b)); }
static inline int f_hl(int a, int b) { return held(2LL * hi(a) * lo(b)); }
static inline int f_lh(int a, int b) { return held(2LL * lo(a) * hi(b)); }
static inline int f_hh(int a, int b) { return held(2LL * hi(a) * hi(b)); }
static inline int m_hl(int a, int b) { return hi(a) * lo(b); }
static inline int add_s(int a, int b) { return held((long long)a + b); }
static inline int sub_s(int a, int b) { return held((long long)a - b); }
static inline int p_mul(int a, int b) { return two(h16((hi(a) * hi(b)) >> 15), h16((lo(a) * lo(b)) >> 15)); }
static inline int p_add(int a, int b) { return two(hi(a) + hi(b), lo(a) + lo(b)); }
static inline int p_sub(int a, int b) { return two(hi(a) - hi(b), lo(a) - lo(b)); }
static inline int p_add_s(int a, int b) { return two(h16(hi(a) + hi(b)), h16(lo(a) + lo(b))); }
static inline int p_hh(int a, int b) { return two(hi(a), hi(b)); }
static inline int p_ll(int a, int b) { return two(lo(a), lo(b)); }
static inline int p_half(int a) { return two(hi(a) >> 1, lo(a) >> 1); }
static inline int p_abs(int a) { return two(h16(hi(a) < 0 ? -hi(a) : hi(a)), h16(lo(a) < 0 ? -lo(a) : lo(a))); }
static inline int abs_s(int a) { return a < 0 ? held(-(long long)a) : a; }
static inline int p_twice(int a) { return two(h16(hi(a) * 2), h16(lo(a) * 2)); }
template <int N> static inline int shl_s(int a) { return held((long long)a << N); }
#endif
static inline int both_sides(int v) { return p_ll(v, v); }
static inline int sat16(int v) { return shl_s<16>(v) >> 16; }
// One pole toward u, whose high half is Q14: the state s is Q30, its own high half Q14 too; g Q15.
static inline void pole_h(int& s, int u, int g) { s += f_hl(p_sub(u, s), g); }
// 1.5v - 0.5v^3 of both halves (Q15). The last sum is held: at the very top it comes to 32,768, one too many.
static inline int p_soft(int v) { return p_add_s(p_sub(v, p_half(p_mul(p_mul(v, v), v))), p_half(v)); }
// One pole toward u (Q15, within +-1): the state s is Q30, g Q15.
static inline void pole(int& s, int u, int g) { s += m16((u - (s >> 15)) >> 1, g) << 1; }
// 1.5v - 0.5v^3 of v held to +-1 (Q15).
static inline int soft16(int v) {
    v = clamp(v, -32767, 32767);                               // not -32768: its square, 32768, would not fit 16 bits
    int v3 = m16(m16(v, v) >> 15, v) >> 15;
    return v + (v >> 1) - (v3 >> 1);
}

// CMOS: a drive of CMOS inverters at the end of the sound, in stereo. Two inverter stages one after the other, as a CMOS overdrive has them:
// each a soft limit fed a little off its middle (so it clips sooner on one side: even harmonics), the second turning
// the first over and driving it x2. Both sides the same. Then the offset out and only the fizz above 11 kHz rolled
// off (a dip of the middle after it is left out: it cost a third more). s: offset, top (Q30 each).
enum { CM_BIAS = 8192, CM_BIAS_OUT = 12032, CM_NORM = 23900, CM_KEEP = 12800, CM_KEEP_FALL = 66, CM_TOP_G = 25930 };
static int line_x[HALF], line_s[HALF], line_n[HALF];             // one voice's half block at a time
static int line_p[HALF];                                        // the same in stereo: the right side high, the left low

// A random word from a seed: xorshift, shifts only.
static inline u32 next_random(u32 r) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; return r; }

// Divisions that hang on a knob alone, kept until it moves (the voices are rendered one after the other).
static int kept_fold = -1, kept_keep, kept_pd = -1;
static u32 kept_s1, kept_s2;

// The oscillators with PHASE on: the bent cosine (COS), the CZ's resonant wave (RESO), or one turning into the other.
struct Bent { u32 phase, step, sh, inv, sub_up, pw, knee, s1, s2, reso_k; int pd_mix, reso_mix, saw_g, pul_g, sub_g; };
static inline int sine_of(int z) {                             // a sine of a phase held in 16 bits, from a parabola
    return shl_s<3>(m16(z, p_sub(32767, p_abs(z)))) >> 16;
}
template <int COS, int RESO> static inline void bent_saw(Bent& b) {
    u32 phase = b.phase;
    int turned = b.sub_up ? 0 : -1;                            // the sub's lower half: ~(32767 + e) is -32768 - e
    const u32 step = b.step, pw = b.pw, knee = b.knee, s1 = b.s1, s2 = b.s2;
    const int pd_mix = b.pd_mix, sub_g = b.sub_g;
    const u32 near = step < 0x80000000u ? step + step : 0xffffffffu;   // within a step of a jump, on either side of it
    for (u32 n = 0; n < (u32)HALF; ++n) {
        phase += step;
        int e0 = 0, sub_e = 0;                                 // the sub after the jump: the new sign, or the coming one
        if (phase + step <= near) {
            if (phase < step) { turned = ~turned; e0 = edge_past(phase, b.sh, b.inv); sub_e = e0; }
            else if (0u - phase <= step) { e0 = edge_before(0u - phase, b.sh, b.inv); sub_e = -e0; }
        }
        int saw = 0;
        if (COS) {                                             // the cosine of a phase bent at the knee (reaching 1/2 there)
            u32 t16 = phase >> 16;
            u32 tw = t16 < knee ? (t16 * s1) >> 16 : 32768u + (((t16 - knee) * s2) >> 16);
            int pd = sine_of((int)(short)(tw - 16384u));       // -cos of the warped phase, as a sine a quarter on
            if (pd_mix == 32767) saw = pd;
            else {
                saw = (int)((phase >> 17) << 1) - 32768 - e0;
                saw += m16((pd - saw) >> 1, pd_mix) >> 14;
            }
        }
        if (RESO) {                                            // a sine at reso_k x the pitch, reset each cycle, faded along it
            int rs = sine_of((int)(((phase >> 8) * b.reso_k) >> 16 & 0xffffu) - 32768);
            int rz = shl_s<2>(m16(rs, 32767 - (int)(phase >> 17))) >> 16;   // x2: the fade halves it
            saw = COS ? saw + (m16((rz - saw) >> 1, b.reso_mix) >> 14) : rz;
        }
        int pul = (phase < pw ? 32767 : -32768) + e0;
        u32 rel = phase - pw;
        if (rel + step <= near) {
            if (rel < step) pul -= edge_past(rel, b.sh, b.inv);
            else if (0u - rel <= step) pul -= edge_before(0u - rel, b.sh, b.inv);
        }
        line_x[n] = sat16((m16(sat16(saw) >> 1, b.saw_g) + m16(pul >> 1, b.pul_g)) >> 14);
        if (sub_g) line_s[n] = m16(((32767 + sub_e) ^ turned) >> 1, sub_g);
    }
    b.phase = phase; b.sub_up = turned ? 0u : 1u;
}

template <int MIXED> static inline void high_pass(int& state, int hp_g, int noise_g, int rd, int comp) {
    int hp = state;
    for (u32 n = 0; n < (u32)HALF; ++n) {
        int x = line_x[n], hiss = line_n[n];
        if (MIXED) x = shl_s<16>(x + ((line_s[n] + m16(hiss, noise_g)) >> 14)) >> 1;
        else x <<= 15;                                        // Q30: its high half Q14
        pole_h(hp, x, hp_g);
        int xi = shl_s<3>(f_hl(p_sub(x, hp), rd)) >> 16;      // RES: the input driven up to x3 into the soft limit
        line_x[n] = xi + (m16(xi, comp) >> 15) + (hiss >> 7);   // a breath of noise lets a high resonance start
    }
    state = hp;
}

// The half block out of line_p at the full rate: each side's level (Q14), the soft limit and, with DROP, a gain moving
// in a straight line (both sides in one word, Q15): the voice falls away and comes back, no click.
template <int DROP> static inline void put_out(int* o, int& last_r, int& last_l, int g_r, int g_l, int g, int inc) {
    int was_l = last_l >> 1, was_r = last_r >> 1;
    for (u32 n = 0; n < (u32)HALF; ++n) {
        int x = line_p[n];
        x = p_soft(p_hh(shl_s<1>(f_hl(x, g_r)), shl_s<1>(f_ll(x, g_l))));
        if (DROP) { x = p_mul(x, g); g = p_add(g, inc); }
        int l = x << 16, r = (int)((u32)x & 0xffff0000u), l2 = l >> 1, r2 = r >> 1;
        o[0] = was_l + l2;                                    // halfway from the last sample, then this one
        o[1] = was_r + r2;
        o[2] = l; o[3] = r;
        o += 4;
        was_l = l2; was_r = r2;
    }
    last_l = was_l << 1; last_r = was_r << 1;
}

// One tap of the chorus at half the rate, straight between two samples of the line: dst gets it times g (Q31), added
// to what is there with ADD. pos: where it reads, Q16 (the line's length wraps it), inc: how far on each time.
template <int ADD> static inline void read_tap(int* dst, const short* buf, u32 pos, u32 inc, int g) {
    for (u32 n = 0; n < (u32)(HALF / 2); ++n) {
        const short* at = buf + ((pos >> 16) & CH_MASK);
        int f = (int)((pos & 0xffffu) >> 1), a = at[0], b = at[1];
        pos += inc;
        a = f_ll(a + (m16((b - a) >> 1, f) >> 14), g);
        dst[n] = ADD ? add_s(dst[n], a) : a;
    }
}

extern "C" void barbiecan_render(const Op1fVoiceBlock* now) OP1F_NAMED("barbiecan_render");
extern "C" void barbiecan_render(const Op1fVoiceBlock* now) {
    int* out = now->out;
    Voice* v = (Voice*)now->state;
    u32 voice = now->voice < (u32)VOICES ? now->voice : 0u;
    if (now->bytes < (u32)BLOCK_LEVEL_9 || v == 0) {
        for (u32 k = 0; k < 2u * (u32)FRAMES; ++k) out[k] = 0;
        return;
    }
    // A new block begins when a voice comes that this one has had: in whatever order the unit takes them (up to v29 this
    // took them to come in order, and one block counted as several when they did not).
    if (block_voices & (1u << voice)) { block_clock = block_clock + 1u; block_voices = 0; block_mixed = 0; }
    else if (block_voices != 0u && voice < last_voice && !block_mixed) { block_mixed = 1; blocks_mixed = blocks_mixed + 1u; }
    block_voices |= 1u << voice;
    last_voice = voice;
    u32 clock = block_clock;

    if (now->events & (u32)OP1F_VOICE_FRESH) {                          // handed anew: nothing it held is this note's
        v->sounding = 0; v->stage = 0; v->env = 0; v->hp = 0;
        v->s1 = v->s2 = v->s3 = v->s4 = 0; v->last_l = v->last_r = 0;
        v->ch_mode = -1;                                       // set at the first block from the note's own mode
        v->wander = v->wander_to = 0; 
        v->dc_l = v->dc_r = 0; v->amp = 0;
        v->cm_lp[0] = v->cm_lp[1] = v->cm_a[0] = v->cm_a[1] = v->cm_b[0] = v->cm_b[1] = 0;
        for (int k = 0; k < 4; ++k) v->pre[k] = v->post_l[k] = v->post_r[k] = 0;
        v->lcg = 0x9e3779b9u * (voice + 1u);
        for (u32 k = 0; k < (u32)CH_LEN + 2u; ++k) v->buf[k] = 0;
    }
    u32 rnd = next_random((v->lcg | 1u) ^ (clock * 0x85ebca6bu));       // this block's own chance
    if (now->events & (u32)OP1F_VOICE_BEGINS) {
        v->sounding = 1; v->stage = 1;
        v->pan = (int)(rnd >> 17) - 16384;                     // each note its own place
        rnd = next_random(rnd);
        v->r_att = (int)(rnd & 255u) - 128; v->r_dec = (int)((rnd >> 8) & 255u) - 128; v->r_rel = (int)((rnd >> 16) & 255u) - 128;
        v->a_att = (int)(rnd >> 24);
        rnd = next_random(rnd);
        v->a_rel = (int)(rnd >> 24);
        if (!v->sounding) v->amp = 0;                          // a note handed on while it rang starts from where it was
        rnd = next_random(rnd);
    }
    if ((now->events & (u32)OP1F_VOICE_ENDS) && v->stage) v->stage = 3;
    if (!v->sounding) {
        for (u32 k = 0; k < 2u * (u32)FRAMES; ++k) out[k] = 0;
        seen_env[voice] = 0;
        return;
    }

    unsigned more_count = 0;
    const int* more = op1f_more_of_voice(now, &more_count);
    const int* p = now->values;
    int shape = more_count > SHAPE ? clamp(more[SHAPE], 0, 3) : 1;
    int chorus = more_count > CHORUS ? clamp(more[CHORUS], 0, 3) : 1;
    int kybd = more_count > KYBD ? clamp(more[KYBD], 0, 100) : 60;
    int fold = more_count > FOLD ? clamp(more[FOLD], 0, 100) : 0;
    int phase_d = more_count > PHASE ? clamp(more[PHASE], 0, 100) : 0;
    int cmos = more_count > CMOS ? clamp(more[CMOS], 0, 100) : 0;
    int pan_w = more_count > PAN ? clamp(more[PAN], 0, 100) : 50;
    int vintage = more_count > VINTAGE ? clamp(more[VINTAGE], 0, 100) : 20;
    int drops = more_count > DROPS ? clamp(more[DROPS], 0, 100) : 0;
    int snags = more_count > SNAGS ? clamp(more[SNAGS], 0, 100) : 0;
    int dice = more_count > DICE ? clamp(more[DICE], 0, 100) : 0;
    int range = more_count > RANGE ? clamp(more[RANGE], 0, 2) : 1;
    int osc = clamp(p[OSC], 0, 100), pwm = clamp(p[PWM], 0, 100), freq = clamp(p[FREQ], 0, 100);
    int hpf = clamp(p[HPF], 0, 100), sub = clamp(p[SUB], 0, 100), noise = clamp(p[NOISE], 0, 100);
    int res = clamp(p[RES], 0, 100), env_amt = clamp(p[ENV], -100, 100);
    pwm = clamp(pwm + ((VAR_PWM[voice] * (vintage + ((vintage * vintage * 41) >> 12)) * 41) >> 11), 0, 100);

    // The tape: once a block, whatever voice comes first.
    if (clock != tape_clock) {
        tape_clock = clock;
        u32 t = tape_rnd = next_random(tape_rnd);
        tape_dip = 0;
        if (tape_snag_left > 0) {
            int done = tape_snag_length - tape_snag_left, side = done < tape_snag_left ? done : tape_snag_left;
            tape_dip = (side < 4 ? side : 4) * tape_snag_step;   // down in four blocks, held, back in four
            --tape_snag_left;
        } else {
            bool now_one = false;
            if (snags == 0) tape_snag_again = 0;
            if (tape_snag_again > 0) now_one = --tape_snag_again == 0;
            else now_one = (int)(t >> 8) < along(SNAG_CHANCE, snags);
            if (now_one) {
                u32 q = tape_rnd = next_random(next_random(tape_rnd));
                tape_snag_length = tape_snag_left = 13 + (int)(q & 7u);   // 19 to 29 ms
                // a full one's pitch falls by 0.21 to 0.38 (Q15), here a quarter of it: the way of each of the four blocks
                tape_snag_step = ((1719 + (int)((((q >> 4) & 1023u) * 1380u) >> 10)) * along(SNAG_DEEP, snags)) >> 15;
                tape_snag_again = (q & 0x4000u) ? 20 + (int)((q >> 16) & 63u) : 0;   // every other one has another 30 to 120 ms on
                snags_heard = snags_heard + 1u;
            }
        }
        t = tape_rnd = next_random(tape_rnd);
        tape_drop_from_l = tape_drop_gl; tape_drop_from_r = tape_drop_gr;
        if (tape_drop_left == 0 && drops > 0 && tape_drop_gl == 32767 && tape_drop_gr == 32767
            && (int)(t & 0xffffu) < ((drops * drops * 117) >> 13)) {
            tape_drop_left = 34 + (int)((t >> 16) & 95u);       // about 1.5 a second at 100
            int side = (int)(((t >> 24) * 3u) >> 8);            // the left alone, the right alone, or both
            tape_drop_side = side == 0 ? 1 : side == 1 ? 2 : 3;
            drops_heard = drops_heard + 1u;
        }
        int out_l = tape_drop_left > 0 && (tape_drop_side & 1), out_r = tape_drop_left > 0 && (tape_drop_side & 2);
        if (tape_drop_left > 0) --tape_drop_left;
        // out in two blocks, back in four
        tape_drop_gl = out_l ? (tape_drop_gl > 16384 ? tape_drop_gl - 16384 : 0) : (tape_drop_gl + 8192 > 32767 ? 32767 : tape_drop_gl + 8192);
        tape_drop_gr = out_r ? (tape_drop_gr > 16384 ? tape_drop_gr - 16384 : 0) : (tape_drop_gr + 8192 > 32767 ? 32767 : tape_drop_gr + 8192);
        dropping = tape_drop_left > 0 ? 1u : 0u;
    }
    // VINTAGE grows faster toward the top: 50 is as listed x 0.75, 100 twice as listed.
    int vint = vintage + ((vintage * vintage * 41) >> 12);
    // VINTAGE's moves on the pitch: the voice's own few cents and a slow wander.
    if (((rnd >> 8) & 63u) == 0u)                              // about every 90 ms the wander heads somewhere new
        v->wander_to = (((int)(rnd >> 16) - 32768) * vint) >> 11;   // up to +-12 cents
    v->wander += (v->wander_to - v->wander) >> 5;
    rnd = next_random(rnd);
    int cents256 = v->wander + ((VAR_PITCH[voice] * vint * 5243) >> 10);   // the voice's own: up to +-20 cents
    // DICE: each note's own times: each note's level comes in up to 40 ms later than the unit's envelope says, and
    // after its key is let go may fall away sooner (a time constant down to 0.3 s); the unit's envelope stays the
    // shape around it.
    int amp_from = v->amp;
    if (v->stage == 3) v->amp -= (v->amp * ((dice * v->a_rel * 421) >> 16)) >> 15;
    else if (v->amp < 32767) {
        int blocks = 1 + ((dice * v->a_att * 72) >> 16);     // 1 .. 28 blocks
        int up = blocks <= 1 ? 32767 : (int)udiv(32767u, (u32)blocks);
        v->amp = v->amp + up > 32767 ? 32767 : v->amp + up;
    }
    // two gains, each in a straight line over the half block: DICE's level, and the drop, which comes last of all
    const int dice_from = (32767 * amp_from) >> 15, dice_to = (32767 * v->amp) >> 15, dice_inc = (dice_to - dice_from) >> 6;
    const int gl_from = tape_drop_from_l, gr_from = tape_drop_from_r;
    const int gl_inc = (tape_drop_gl - gl_from) >> 6, gr_inc = (tape_drop_gr - gr_from) >> 6;
    const int diced = dice_from < 32766 || dice_to < 32766;
    const int dropped = gl_from < 32766 || tape_drop_gl < 32766 || gr_from < 32766 || tape_drop_gr < 32766;
    v->lcg = next_random(rnd);

    // The pitch: the voice's cents (1/4096 of the step is 0.42 cents).
    u32 step = now->step;
    if (range <= 0) step >>= 1;                               // 16', 8', 4'
    else if (range >= 2 && step < 0x7fffffffu) step <<= 1;
    step += (u32)((int)(step >> 12) * ((cents256 * 152) >> 14));
    step -= (step >> 15) * (u32)tape_dip;                     // a snag
    if (step < 16384u) step = 16384u;
    seen_step[voice] = step;
    // The voice is computed at 44,100 Hz, a sample for every two of the unit's, and drawn out between them.
    if (step > 0x7fffffffu) step = 0x7fffffffu;
    step <<= 1;

    // PolyBLEP's reciprocal: 1/step, so that a phase near an edge becomes a fraction of a sample (r = rel/step, Q15).
    u32 sh = (u32)(top_bit(step) - 14);
    if ((int)sh < 0) sh = 0;
    u32 inv = step >= 16384u ? udiv30(step >> sh) : udiv(1u << 30, step);                    // step >> sh is 2^14..2^15-1: inv 2^15..2^16

    // The mix, Q15 gains (each wave halved before its multiply, so the sum is taken back by 14).
    int both = osc * (100 - osc) * 2;                         // the middle a little louder: 17,000 each at 50
    int saw_g = osc * 240 + both, pul_g = (100 - osc) * 240 + both;
    int sub_g = sub * 200, noise_g = noise * 150;
    // FOLD, after the filter: the filtered wave made up to 20 times louder (8.6 at rest, all of it at the top of the
    // filter envelope), folded back each time it would pass full scale. Grows with the square of the knob.
    int fold_a = (fold * fold * 2009) >> 12;                  // 0 .. 4,904 (x0 .. x19 of Q8)
    if (fold != kept_fold) { kept_fold = fold; kept_keep = fold ? (int)udiv(32767u << 8, (u32)(256 + fold * 8)) : 32767; }
    const int fold_keep = kept_keep;                          // the folded wave near full: 1 .. 0.24
    // PHASE: the oscillator's place taken by a phase-distorted cosine. The first half bends it, as the CZ synths do:
    // its knee moves from the middle (a plain cosine) to 5 % of the cycle, a sharp edge (the first sixth fades it in).
    // The second half turns it into the CZ's resonant wave: a sine at a rising multiple of the pitch (1 to 16), reset
    // every cycle and faded out along it, as hard sync sounds.
    int pd_lo = phase_d > 50 ? 50 : phase_d;
    u32 knee = (u32)(32768 - pd_lo * 590);                     // where the warped phase reaches its middle, of 65,536
    if (pd_lo != kept_pd) {
        kept_pd = pd_lo;
        kept_s1 = pd_lo ? udiv(1u << 31, knee) : 0u; kept_s2 = pd_lo ? udiv(1u << 31, 65536u - knee) : 0u;
    }
    const u32 pd_s1 = kept_s1, pd_s2 = kept_s2;
    int pd_mix = phase_d >= 16 ? 32767 : phase_d * 2048;
    int pd_hi = phase_d > 50 ? phase_d - 50 : 0;
    u32 reso_k = 256u + (u32)((pd_hi * pd_hi * 1573) >> 10);   // Q8: x1 .. x16
    int reso_mix = pd_hi >= 16 ? 32767 : pd_hi * 2048;         // 0 .. 1 (Q15): from 66 the resonant wave alone
    int pan = clamp((v->pan * pan_w * 10) >> 10, -16384, 16384);   // PAN: at 100 the far side silent, at 50 half as loud
    int pan_l = 16384 - (pan > 0 ? pan : 0), pan_r = 16384 + (pan < 0 ? pan : 0);   // Q14: the far side only quieter
    u32 pw = 0x80000000u + (u32)pwm * 19327352u;             // 50 % to 95 %
    int hp_g = HPF_G[hpf];
    // CMOS, after the chorus (an inverter clipping unevenly, mixed with the clean sound): up to 50 the distorted sound is mixed in, driven x4; from 50 to 100 it is all distorted and
    // driven up to x16. Each side clips on its own side first (left low, right high), so the two break up
    // differently; the offset is taken out, the top rolled off at 6 kHz against the fizz, the mids dipped about 1 kHz.
    int cm_g = cmos <= 50 ? 512 : 512 + (cmos - 50) * 31;     // Q8: x2, from 50 up to x8 (the second stage x2 more)
    int cm_mix = cmos >= 50 ? 32767 : cmos * 655;
    int cm_keep = cmos <= 50 ? CM_KEEP : CM_KEEP - (cmos - 50) * CM_KEEP_FALL;   // the driven sound's level

    // The filter's index at this block: the knob, the key, the voice's own few steps, the envelope (each tick).
    int key = step_index(now->step) - step_index(REF_STEP);
    int base = 60 + freq * 9 + ((key * kybd * 655) >> 16) + ((VAR_CUT[voice] * vint * 41) >> 11);
    int rq = res * 347;                                       // 0..1.06 of the ringing point: rings by itself at the top
    int comp = (rq * rq) >> 16;                               // input lift with the resonance: 0..0.56 (Q15)
    // RES drives the filter: the input up to 3 times louder into the filter's soft limit at 100 (the
    // feedback is left as it was, so it rings at the same place); the level brought back after.
    int rd = 4096 + ((res * res * 3355) >> 12);               // Q12: x1 .. x3
    int r_keep = 32767 - ((res * res * 1311) >> 10);           // 1 .. 0.6
    const int* sh_env = ENV_SHAPES[shape];
    // DICE: this note's filter envelope a little faster or slower, attack, decay and release each its own (Q8: up to
    // +-37 % at 100)
    int att_f = 256 + ((v->r_att * dice * 3) >> 8), dec_f = 256 + ((v->r_dec * dice * 3) >> 8);
    int rel_f = 256 + ((v->r_rel * dice * 3) >> 8);
    int env_att = (sh_env[0] >> 8) * att_f, env_dec = sh_env[1] * dec_f, env_rel = sh_env[3] * rel_f;

    // The chorus's two taps this block, Q16 samples, from the block's start to its end, in opposite phase; and each wet
    // path's gain, louder while its delay is short.
    // I+II is I and II at once: the line read at four taps, two a side, each pair swept by its own triangle.
    // A change of mode goes through the dry sound, as junox does it: the chorus fades out (16 blocks, ~23 ms), the
    // mode changes, the line is emptied if it was off, and the chorus fades back in. No jump in delay or mix: no click.
    if (v->ch_mode < 0) { v->ch_mode = chorus; v->ch_mix = chorus ? 32767 : 0; }   // a fresh note: no fade
    int run = v->ch_mode, mix = v->ch_mix;
    int target = run != chorus ? 0 : run ? 32767 : 0;
    int mix_end = mix < target ? (mix + CH_FADE > target ? target : mix + CH_FADE)
                               : (mix - CH_FADE < target ? target : mix - CH_FADE);
    if (mix_end == 0 && run != chorus) {
        if (run == 0) {
            for (u32 k = 0; k < (u32)CH_LEN + 2u; ++k) v->buf[k] = 0;
            for (int k = 0; k < 4; ++k) v->pre[k] = v->post_l[k] = v->post_r[k] = 0;
        }
        v->ch_mode = chorus;                                   // from the next block
    }
    v->ch_mix = mix_end;
    int mix_inc = (mix_end - mix) >> 6;
    int fading = mix != 32767 || mix_end != 32767;
    int mode = run == 3 ? 1 : run;
    u32 ch_ph = clock * CH_RATE[mode], ch_next = ch_ph + CH_RATE[mode];
    int lfo0 = tri(ch_ph), lfo1 = tri(ch_next), centre = CH_CENTRE[mode];
    int depth8 = CH_DEPTH[mode] >> 8;
    int dl0 = centre + ((lfo0 * depth8) >> 7), dl1 = centre + ((lfo1 * depth8) >> 7);
    int dr0 = centre - ((lfo0 * depth8) >> 7), dr1 = centre - ((lfo1 * depth8) >> 7);
    int dl = dl0, dr = dr0, dl_inc = (dl1 - dl0) >> 6, dr_inc = (dr1 - dr0) >> 6;
    int lfo_mid = (lfo0 + lfo1) >> 1;
    int wet_gl = (CH_WET * (32768 - ((lfo_mid * CH_GAIN_MOD[run]) >> 15))) >> 15;
    int wet_gr = (CH_WET * (32768 + ((lfo_mid * CH_GAIN_MOD[run]) >> 15))) >> 15;
    if (wet_gl > 32767) wet_gl = 32767;
    if (wet_gr > 32767) wet_gr = 32767;
    int el = 0, er = 0, el_inc = 0, er_inc = 0;                   // the second pair, II's, at I+II
    if (run == 3) {
        u32 ph2 = clock * CH_RATE[2], next2 = ph2 + CH_RATE[2];
        int m0 = tri(ph2), m1 = tri(next2), d2 = CH_DEPTH[2] >> 8;
        int el0 = CH_CENTRE[2] + ((m0 * d2) >> 7), el1 = CH_CENTRE[2] + ((m1 * d2) >> 7);
        int er0 = CH_CENTRE[2] - ((m0 * d2) >> 7), er1 = CH_CENTRE[2] - ((m1 * d2) >> 7);
        el = el0; er = er0; el_inc = (el1 - el0) >> 6; er_inc = (er1 - er0) >> 6;
    }

    // the resonant wave's multiple held below 0.35 of a cycle a sample, so it does not fold back over the top
    if (pd_hi) { u32 k_max = udiv(1503238553u, (step >> 8) | 1u); if (reso_k > k_max) reso_k = k_max < 256u ? 256u : k_max; }
    u32 phase = v->phase, rng = v->lcg | 1u, sub_up = v->sub_up, w = v->w;
    int s1 = v->s1, s2 = v->s2, s3 = v->s3, s4 = v->s4, hp = v->hp, env = v->env;
    int last_l = v->last_l, last_r = v->last_r;
    short* buf = v->buf;
    int pre1 = v->pre[0], pre2 = v->pre[1];
    // The voice in passes over the half block, each with few enough values to stay in the registers: the envelope's
    // ticks, the noise, the oscillators, the filter, then only the parts that are on.
    int tg[HALF / TICK], tk[HALF / TICK], tf[HALF / TICK];
    for (u32 n = 0; n < (u32)(HALF / TICK); ++n) {
        if (v->stage == 1) { env += env_att; if (env >= (1 << 30)) { env = 1 << 30; v->stage = 2; } }
        else if (v->stage == 2) env -= mulq15(env - sh_env[2], env_dec) >> 8;
        else if (v->stage == 3) env -= mulq15(env, env_rel) >> 8;
        int idx = clamp(base + (((env >> 15) * env_amt * 7) >> 15), 0, CUT_STEPS - 1);
        tg[n] = CUT_G[idx];
        int k = (CUT_K[idx] * rq) >> 15;                      // Q12, held to 16 bits
        tk[n] = k > 32767 ? 32767 : k;
        tf[n] = 256 + ((fold_a * (13107 + (((env >> 15) * 19661) >> 15))) >> 15);
    }
    for (u32 n = 0; n < (u32)HALF; n += 2u) {                 // two of the noise's samples from each random word
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;  // xorshift: shifts only
        line_n[n] = (int)rng >> 17;                           // +-16384
        line_n[n + 1u] = (int)(short)rng >> 1;
    }
    if (!phase_d) {
        for (u32 n = 0; n < (u32)HALF; ++n) {
            phase += step;
            int e0 = 0;
            if (phase < step) { sub_up ^= 1u; e0 = edge_past(phase, sh, inv); }
            else if (0u - phase <= step) e0 = edge_before(0u - phase, sh, inv);
            int saw = (int)((phase >> 17) << 1) - 32768 - e0;
            int pul = (phase < pw ? 32767 : -32768) + e0;
            u32 rel = phase - pw;
            if (rel < step) pul -= edge_past(rel, sh, inv);
            else if (0u - rel <= step) pul -= edge_before(0u - rel, sh, inv);
            line_x[n] = sat16((m16(sat16(saw) >> 1, saw_g) + m16(pul >> 1, pul_g)) >> 14);
            if (sub_g) {
                int sub_e = (phase < step) ? e0 : -e0;
                int sq = sub_up ? 32767 + sub_e : -32768 - sub_e;
                line_s[n] = m16(sq >> 1, sub_g);
            }
        }
    } else {
        Bent b = {phase, step, sh, inv, sub_up, pw, knee, pd_s1, pd_s2, reso_k, pd_mix, reso_mix, saw_g, pul_g, sub_g};
        if (!pd_hi) bent_saw<1, 0>(b);
        else if (reso_mix < 32767) bent_saw<1, 1>(b);
        else bent_saw<0, 1>(b);                               // from 66 all of it the resonant wave, the bent cosine skipped
        phase = b.phase; sub_up = b.sub_up;
    }
    // SUB and NOISE in, then the HPF: never off, 8 Hz at 0 keeps the pulse's offset out; the drive into the filter
    if (!sub_g && noise_g) for (u32 n = 0; n < (u32)HALF; ++n) line_s[n] = 0;
    if (sub_g || noise_g) high_pass<1>(hp, hp_g, noise_g, rd, comp);
    else high_pass<0>(hp, hp_g, 0, rd, comp);
    // VCF: four poles, feedback through a soft limit; everything at half its size (Q14), so nothing passes 16 bits
    for (u32 q = 0; q < (u32)(HALF / TICK); ++q) {
        const int g = tg[q], k = tk[q];
        int* px = line_x + q * TICK;
        for (u32 n = 0; n < (u32)TICK; ++n) {
            int h = clamp((px[n] >> 1) - (m_hl(s4, k) >> 12), -24576, 24576);   // v - 4/27 v^3 of v held to +-1.5, h = v/2
            int h3 = m16(m16(h, h) >> 15, h) >> 15;
            int u = (h - (m16(h3, 19418) >> 15)) << 16;
            pole_h(s1, u, g);
            pole_h(s2, s1, g);
            pole_h(s3, s2, g);
            pole_h(s4, s3, g);
            px[n] = m_hl(shl_s<1>(s4), r_keep) >> 15;         // Q15, the drive's level back: a saw alone sits near -9 dB
        }
    }
    if (fold_a)                                               // FOLD, after the filter: a triangle of the driven wave
        for (u32 q = 0; q < (u32)(HALF / TICK); ++q) {
            const int by = tf[q];
            int* px = line_x + q * TICK;
            for (u32 n = 0; n < (u32)TICK; ++n) {
                int a = abs_s((int)((u32)((m16(px[n], by) >> 8) + 98304) << 15));   // how far from a fold, 65,536 is 2^31
                px[n] = m_hl(shl_s<1>(0x40000000 - a), fold_keep) >> 15;
            }
        }
    // From here on both sides at once, in line_p.
    if (run) {                                                // Chorus
        short* line = buf + (w & CH_MASK);                    // w is always a whole number of half blocks: no wrap inside one
        for (u32 n = 0; n < (u32)HALF; ++n) {                 // the line's input filter, two poles, then the line
            pole_h(pre1, line_x[n] << 15, CH_PRE_G); pole_h(pre2, pre1, CH_PRE_G);
            *line++ = (short)(shl_s<1>(pre2) >> 16);
        }
        buf[CH_LEN] = buf[0];
        // the taps at half the rate; the line is filled first: it holds the longest delay and this half block
        int g_l = wet_gl, g_r = wet_gr;
        if (run == 3) { g_l = (wet_gl * 23170) >> 15; g_r = (wet_gr * 23170) >> 15; }   // each side two taps x 0.707
        read_tap<0>(line_s, buf, (w << 16) - (u32)dl, 0x20000u - (u32)(dl_inc << 1), g_l);
        read_tap<0>(line_n, buf, (w << 16) - (u32)dr, 0x20000u - (u32)(dr_inc << 1), g_r);
        if (run == 3) {                                       // II's pair too
            read_tap<1>(line_s, buf, (w << 16) - (u32)el, 0x20000u - (u32)(el_inc << 1), g_l);
            read_tap<1>(line_n, buf, (w << 16) - (u32)er, 0x20000u - (u32)(er_inc << 1), g_r);
        }
        const int dry = both_sides(CH_DRY);
        int was = v->post_l[0];
        for (u32 n = 0; n < (u32)(HALF / 2); ++n) {
            int wet = p_hh(line_n[n], line_s[n]);
            line_p[2u * n] = p_add_s(p_mul(both_sides(line_x[2u * n]), dry), p_add(p_half(was), p_half(wet)));
            line_p[2u * n + 1u] = p_add_s(p_mul(both_sides(line_x[2u * n + 1u]), dry), wet);
            was = wet;
        }
        v->post_l[0] = was;
        if (fading)                                           // through the fade: dry at 0, chorus at full
            for (u32 n = 0; n < (u32)HALF; ++n) {
                line_p[n] = p_add_s(p_mul(line_p[n], both_sides(mix)), p_mul(both_sides(line_x[n]), both_sides(32767 - mix)));
                mix += mix_inc;
            }
        w += HALF;
    } else {
        for (u32 n = 0; n < (u32)HALF; ++n) line_p[n] = both_sides(line_x[n]);
    }
    if (cmos) {                                               // CMOS, in stereo after the chorus, both sides alike
        const int bias = CM_BIAS << 8, off = both_sides(CM_BIAS_OUT >> 1);
        const int drive = p_ll(CM_NORM, cm_g), poles = p_ll(47, CM_TOP_G);   // two factors a word: fewer words to hold
        const int keep = both_sides(-((CM_NORM * cm_keep) >> 15));   // the second stage's own gain and the level, halved
        int dc_l = v->dc_l, dc_r = v->dc_r, lp_l = v->cm_lp[0], lp_r = v->cm_lp[1];
        int* to = cm_mix < 32767 ? line_s : line_p;
        for (u32 n = 0; n < (u32)HALF; ++n) {
            int x = line_p[n];
            // the first inverter: driven, off its middle, soft; then the second, driven x2 by the first turned over
            int c = p_hh(shl_s<8>(m_hl(x, drive) + bias), shl_s<8>(m16(x, drive) + bias));
            c = p_sub(p_half(p_soft(c)), off);
            c = p_hh(sub_s(CM_BIAS << 16, shl_s<2>(f_hh(c, drive))), sub_s(CM_BIAS << 16, shl_s<2>(f_lh(c, drive))));
            c = p_mul(p_sub(p_half(p_soft(c)), off), keep);   // Q14
            c = p_sub(c, p_hh(dc_r, dc_l));                   // the offset out, about 10 Hz
            dc_r += f_hh(c, poles); dc_l += f_lh(c, poles);
            c = p_sub(c, p_hh(lp_r, lp_l));                   // 11 kHz
            lp_r += f_hl(c, poles); lp_l += f_ll(c, poles);
            to[n] = p_twice(p_hh(lp_r, lp_l));
        }
        v->dc_l = dc_l; v->dc_r = dc_r; v->cm_lp[0] = lp_l; v->cm_lp[1] = lp_r;
        if (cm_mix < 32767) {
            const int wet = both_sides(cm_mix), clean = both_sides(32767 - cm_mix);
            for (u32 n = 0; n < (u32)HALF; ++n) line_p[n] = p_add_s(p_mul(line_p[n], clean), p_mul(line_s[n], wet));
        }
    }
    if (diced) {                                              // DICE's own level of the note, no click
        int g = both_sides(dice_from);
        const int inc = both_sides(dice_inc);
        for (u32 n = 0; n < (u32)HALF; ++n) { line_p[n] = p_mul(line_p[n], g); g = p_add(g, inc); }
    }
    // the level out: PAN, and x1.66 while quiet, rounded off softly into full scale when loud; a drop after all of it
    {
        const int g_l = (pan_l * 53) >> 5, g_r = (pan_r * 53) >> 5;   // Q14
        if (dropped) put_out<1>(out, last_r, last_l, g_r, g_l, p_ll(gr_from, gl_from), p_ll(gr_inc, gl_inc));
        else put_out<0>(out, last_r, last_l, g_r, g_l, 0, 0);
    }
    v->phase = phase; v->sub_up = sub_up; v->w = w;
    v->s1 = s1; v->s2 = s2; v->s3 = s3; v->s4 = s4; v->hp = hp; v->env = env;
    v->last_l = last_l; v->last_r = last_r;
    v->pre[0] = pre1; v->pre[1] = pre2;
    v->lcg = rng;
    seen_env[voice] = (u32)(env >> 14);                       // 0..65536
    seen_block[voice] = clock;
}

// ---------------------------------------------------------------- the page

#define RGB OP1F_COLOUR
static const unsigned WHITE = RGB(0xf2, 0xf2, 0xee), GREY = RGB(0x6a, 0x6e, 0x72), RULE = RGB(0x2a, 0x2c, 0x2e);
static const unsigned DARK_LINE = RGB(0x4c, 0x4f, 0x53), WARM = RGB(0xf6, 0xd2, 0x9c), CORAL = RGB(0xe8, 0x5a, 0x48);
static const unsigned KNOB[4] = {RGB(0x5a, 0x8e, 0xd0), RGB(0xd0, 0x9a, 0x52), RGB(0xc8, 0xca, 0xcc), RGB(0xf0, 0x40, 0x28)};
static const unsigned KNOB_DARK[4] = {RGB(0x2c, 0x46, 0x68), RGB(0x68, 0x4c, 0x28), RGB(0x5c, 0x5e, 0x60), RGB(0x78, 0x22, 0x16)};

// The pages and what their knobs set: a knob of the unit's (below MV) or a more value (MV and up).
// Two pages, brut (the unit's own knobs: 1-4, and 5-8 while shift is held) and force (more values); three views.
enum { BRUT = 0, FORCE = 1, BARBI = 2, PAGES = 3, SHIFTED = 3, VIEWS = 4, MV = 16 };
static const char PAGE_NAMES[PAGES][6] = {"brut", "force", "barbi"};
static const int VIEW_VALUE[VIEWS][4] = {{OSC, SUB, FREQ, HPF}, {MV + PHASE, MV + FOLD, MV + CMOS, MV + PAN},
                                         {MV + VINTAGE, MV + DROPS, MV + SNAGS, MV + DICE}, {PWM, NOISE, RES, ENV}};
static const char VALUE_NAMES[VIEWS][4][8] = {{"osc", "sub", "filter", "hpf"}, {"phase", "fold", "cmos", "pan"},
                                              {"vintage", "drops", "snags", "dice"},
                                              {"pwm", "noise", "res", "env"}};
static const int KNOB_START[VALUES] = {80, 0, 55, 0, 30, 0, 20, 40};
static const int MORE_START[MORE] = {1, 1, 60, 0, 0, 0, 50, 1, 20, 0, 0, 0};
static const int MORE_HIGH[MORE] = {3, 3, 100, 100, 100, 100, 100, 2, 100, 100, 100, 100};
static const int VALUE_X[4] = {10, 168, 304, 470};            // the red column stands to the right, ending at 470
enum { COL_X = 8, COL_W = 120, NUM_DX = 52, NAME_Y = 7, NUMBER_Y = 4, FOOT_Y = 206, LINE_Y = 216, STATUS_W = 52, STATUS_GAP = 12,
       STEP_TURN = 1024 };
static const char SHAPES[4][6] = {"pluck", "med", "long", "hold"};
static const char CHORUSES[4][5] = {"off", "I", "II", "I+II"};

static volatile u32 shown_where, shown_how;
// From the input function to the frame function: the clicks of the ochre, grey and red knobs, the turns taken on the
// reflection and stereo pages, which value was turned last, the page the blue knob's click picked, the help key.
static volatile u32 clicks[KNOBS], turned, page_at, help_on;
static volatile int asked_turn[2][KNOBS];   // force, barbi
static struct { u32 stood, said, clicks_done[KNOBS], popup, popup_until, status_until, order_at; } page;

static void put_number(char* out, int n, int signed_) {
    u32 at = 0;
    if (n < 0) { out[at++] = '-'; n = -n; }
    else if (signed_ && n > 0) out[at++] = '+';
    char digits[12];
    u32 d = 0, u = (u32)n;
    do { u32 tens = 0; while (u >= 10u) { u -= 10u; ++tens; } digits[d++] = (char)('0' + u); u = tens; } while (u && d < 11u);
    while (d) out[at++] = digits[--d];
    out[at] = 0;
}

static int text_len(const char* s) { int n = 0; while (s[n]) ++n; return n; }
static int text_w(const char* s, int scale) { return (6 * text_len(s) - 1) * scale; }
static void centred(void* canvas, int middle, int y, const char* text, unsigned colour, int scale) {
    op1f_paint_text(canvas, middle - (text_w(text, scale) >> 1), y, text, colour, scale);
}

static int heard(u32 where, u32 i, int fallback) {
    int v = fallback;
    if (op1f_param_heard(&op1f_card_barbie_can, ASK, where, i, &v) != 0) v = fallback;
    return v;
}
static int more_heard(u32 where, u32 i, int fallback) {
    int v = fallback;
    if (op1f_more_heard(&op1f_card_barbie_can, ASK, where, i, &v) != 0) v = fallback;
    return v;
}

// What the page draws with: every value as heard (the LFOs' moves in them), eased; the voices' envelopes.
struct Look {
    int knob[VALUES], more[MORE];
    int playing;          // the highest envelope of the sounding voices, 0..65536
    u32 ms;
};

// The sculpture: the owner's picture of it, three towers of solid slabs, one a page (brut, force, barbi), made by
// tools/make_towers.py. A page's four knobs take its own tower apart (its slabs slide apart, split into layers, let out
// small cubes, spread up and down); the pieces of different towers never meet, nor do a tower's own. The towers are
// seen from below in three tones (white side, grey front, dark underside), their slanted edges smoothed, and drawn into
// a picture of the page's own whenever a value moves; the picture is pasted each frame, its black left out.
enum { PIC_X = 146, PIC_Y = 24, PIC_W = 218, PIC_H = 181 };   // all of every tower, taken apart all the way, spread
enum { TONE_SIDE = 232, TONE_FRONT = 108, TONE_UNDER = 30 };
static unsigned short pic[PIC_W * PIC_H];
static u32 pic_key = ~0u;
static int pic_x0 = PIC_X, pic_x1 = PIC_X, pic_y0 = PIC_Y, pic_y1 = PIC_Y;   // where the towers lie, to clear and paste

static short box[MAX_BOXES][6];                               // u0 u1 v0 v1 h0 h1
static int boxes;
static int moved_u, moved_h;                                  // the tower being built, moved by the chorus mode
static void add_box(int u0, int u1, int v0, int v1, int h0, int h1) {
    if (boxes >= MAX_BOXES || u1 <= u0 || v1 <= v0 || h1 <= h0) return;
    u0 += moved_u; u1 += moved_u; h0 += moved_h; h1 += moved_h;
    short* b = box[boxes++];
    b[0] = (short)u0; b[1] = (short)u1; b[2] = (short)v0; b[3] = (short)v1; b[4] = (short)h0; b[5] = (short)h1;
}
static inline int smooth(int u) {                             // 0..256, eased in and out
    u = u < 0 ? 0 : u > 256 ? 256 : u;
    return (u * u * (768 - 2 * u)) >> 16;
}
static const int THIRDS[4] = {0, 65536, 32768, 21846};        // 1/n in 1/65536

// The towers' boxes for the pages' amounts (0..256 each): 0 slide apart, 1 layers, 2 cubes, 3 spread; and the chorus
// mode (in 1/256, eased): each mode past I moves brut a step back and barbi a step forward, on the same rows.
static void build_towers(const int (*a)[4], int mode) {
    boxes = 0;
    for (int t = 0; t < TOWERS; ++t) {
        const Tower& T = TOWER[t];
        int side = t == 0 ? 1 : t == 2 ? -1 : 0;
        moved_u = (side * CHORUS_STEP * (mode - 256)) >> 8;
        moved_h = (moved_u * LIFT) >> 12;
        const int* m = a[t];
        int u0 = T.u, u1 = T.u + T.depth, len = T.length;
        int layers = 1 + ((m[1] * 2 + 128) >> 8), cut = layers > 1 ? smooth(m[1]) : 0;
        for (int k = 0; k < 2; ++k) {
            int side = k ? -1 : 1;
            int dv = side * ((SLIDE * smooth(m[0])) >> 8), dh = side * ((SPREAD * smooth(m[3])) >> 8);
            int top = T.top[k], bot = T.bottom[k], span = top - bot, half_gap = (LAYER_GAP * cut) >> 9;
            for (int j = 0; j < layers; ++j) {
                int lo = bot + ((span * j * THIRDS[layers]) >> 16), hi = bot + ((span * (j + 1) * THIRDS[layers]) >> 16);
                if (j > 0) lo += half_gap;
                if (j < layers - 1) hi -= half_gap;
                int lv = dv + ((j & 1) ? -1 : 1) * ((LAYER_SHIFT * cut) >> 8);
                int sv = T.slot_v[k], g0 = T.slot_lo[k] > lo ? T.slot_lo[k] : lo, g1 = T.slot_hi[k] < hi ? T.slot_hi[k] : hi;
                if (sv && g1 > g0) {                           // the slot through it, where it falls in this layer
                    add_box(u0, u1, lv, lv + sv, lo + dh, hi + dh);
                    add_box(u0, u1, lv + sv, lv + len, lo + dh, g0 + dh);
                    add_box(u0, u1, lv + sv, lv + len, g1 + dh, hi + dh);
                } else {
                    add_box(u0, u1, lv, lv + len, lo + dh, hi + dh);
                }
                if (T.spine_v1 && k == 0 && j == 0)             // the spine hangs under the upper slab's lowest layer
                    add_box(u0, u1, lv + T.spine_v0, lv + T.spine_v1, T.top[1] + dh, lo + dh);
            }
        }
        for (int i = 0; i < TOWER_CUBES; ++i) {                 // the cubes, each a little later, out in front
            const TowerCube& c = TOWER_CUBE[t][i];
            int p = smooth((((m[2] * 346) >> 8) - c.late) * 284 >> 8);
            if (p <= 0) continue;
            int s = (c.size * (p * 3 > 256 ? 256 : p * 3)) >> 8, hs = s >> 1;
            int v = c.v0 + (((c.v1 - c.v0) * p) >> 8), h = c.h0 + (((c.h1 - c.h0) * p) >> 8);
            add_box(c.u - hs, c.u - hs + s, v - hs, v - hs + s, h - hs, h - hs + s);
        }
    }
}

// Where (u, v, h) lands on the page, in 1/256 pixel.
static inline int page_x(int u, int v) { return X0 + ((u * UX + v * VX) >> 8); }
static inline int page_y(int u, int v, int h) { return Y0 + ((u * UY + v * VY - h * HH) >> 8); }

static inline unsigned short grey565(int g) {
    return (unsigned short)(((g >> 3) << 11) | ((g >> 2) << 5) | (g >> 3));
}
// A face with four corners (1/256 pixel) and its edges' slopes (0 for upright), column by column; each column's top and
// bottom pixel get the part of it the face covers, over what is there already.
static void fill_face(const int* x, const int* y, const int* slope, int tone) {
    int xmin = x[0], xmax = x[0];
    for (int i = 1; i < 4; ++i) { if (x[i] < xmin) xmin = x[i]; if (x[i] > xmax) xmax = x[i]; }
    int c0 = (xmin + 128) >> 8, c1 = (xmax + 128) >> 8;
    if (c0 < PIC_X) c0 = PIC_X;
    if (c1 > PIC_X + PIC_W) c1 = PIC_X + PIC_W;
    for (int cx = c0; cx < c1; ++cx) {
        int xc = cx * 256 + 128;
        if (xc < xmin) xc = xmin;
        if (xc > xmax) xc = xmax;
        int ya = 1 << 30, yb = -(1 << 30);
        for (int i = 0; i < 4; ++i) {
            if (!slope[i]) continue;
            int xa = x[i], xb = x[(i + 1) & 3];
            if ((xc < xa && xc < xb) || (xc > xa && xc > xb)) continue;
            int yy = y[i] + (((xc - xa) * slope[i]) >> 12);
            if (yy < ya) ya = yy;
            if (yy > yb) yb = yy;
        }
        if (yb <= ya) continue;
        int r0 = ya >> 8, r1 = (yb - 1) >> 8;
        if (r0 < PIC_Y) r0 = PIC_Y;
        if (r1 > PIC_Y + PIC_H - 1) r1 = PIC_Y + PIC_H - 1;
        if (r0 > r1) continue;
        unsigned short* px = pic + (r0 - PIC_Y) * PIC_W + (cx - PIC_X);
        unsigned short solid = grey565(tone);
        for (int r = r0; r <= r1; ++r, px += PIC_W) {
            int top = r * 256 > ya ? r * 256 : ya, bot = r * 256 + 256 < yb ? r * 256 + 256 : yb, cover = bot - top;
            if (cover >= 250) { *px = solid; continue; }
            int g = (*px >> 5) & 63;
            g = (g << 2) | (g >> 4);
            *px = grey565(g + (((tone - g) * cover) >> 8));
        }
        if (cx < pic_x0) pic_x0 = cx;
        if (cx >= pic_x1) pic_x1 = cx + 1;
        if (r0 < pic_y0) pic_y0 = r0;
        if (r1 >= pic_y1) pic_y1 = r1 + 1;
    }
}

// The boxes' order, back to front: of two boxes that overlap on the page, the one beyond a plane between them goes first.
static u32 before[MAX_BOXES][2];
static int beyond(const short* a, const short* b) {          // a lies beyond b along some axis (the camera looks along +)
    return a[0] >= b[1] || a[2] >= b[3] || a[4] >= b[5];
}
static void draw_towers() {
    for (int y = pic_y0; y < pic_y1; ++y)                      // only where the last towers lay
        for (int x = pic_x0; x < pic_x1; ++x) pic[(y - PIC_Y) * PIC_W + x - PIC_X] = 0;
    pic_x0 = PIC_X + PIC_W; pic_x1 = PIC_X; pic_y0 = PIC_Y + PIC_H; pic_y1 = PIC_Y;
    static short left[MAX_BOXES], right[MAX_BOXES], upper[MAX_BOXES], lower[MAX_BOXES];
    for (int i = 0; i < boxes; ++i) {                           // each box's extent on the page, in pixels
        const short* b = box[i];
        left[i] = (short)(page_x(b[1], b[2]) >> 8); right[i] = (short)((page_x(b[0], b[3]) >> 8) + 1);
        upper[i] = (short)(page_y(b[0], b[2], b[5]) >> 8); lower[i] = (short)((page_y(b[1], b[3], b[4]) >> 8) + 1);
        before[i][0] = before[i][1] = 0u;
    }
    for (int i = 0; i < boxes; ++i)
        for (int j = i + 1; j < boxes; ++j) {
            if (left[i] >= right[j] || left[j] >= right[i] || upper[i] >= lower[j] || upper[j] >= lower[i]) continue;
            if (beyond(box[i], box[j])) before[j][i >> 5] |= 1u << (i & 31);
            else if (beyond(box[j], box[i])) before[i][j >> 5] |= 1u << (j & 31);
        }
    u32 done[2] = {0u, 0u};
    for (int n = 0; n < boxes; ++n) {
        int pick = -1;
        for (int i = 0; i < boxes && pick < 0; ++i)
            if (!(done[i >> 5] & (1u << (i & 31))) && !(before[i][0] & ~done[0]) && !(before[i][1] & ~done[1])) pick = i;
        for (int i = 0; i < boxes && pick < 0; ++i)             // a ring of them (never seen): the first left
            if (!(done[i >> 5] & (1u << (i & 31)))) pick = i;
        done[pick >> 5] |= 1u << (pick & 31);
        const short* b = box[pick];
        int x[4], y[4];
        static const int UPRIGHT_V[4] = {SLOPE_V, 0, SLOPE_V, 0}, UPRIGHT_U[4] = {SLOPE_U, 0, SLOPE_U, 0};
        static const int FLAT[4] = {SLOPE_U, SLOPE_V, SLOPE_U, SLOPE_V};
        // its front (u0): v0h0 v1h0 v1h1 v0h1
        x[0] = x[3] = page_x(b[0], b[2]); x[1] = x[2] = page_x(b[0], b[3]);
        y[0] = page_y(b[0], b[2], b[4]); y[1] = page_y(b[0], b[3], b[4]); y[2] = page_y(b[0], b[3], b[5]); y[3] = page_y(b[0], b[2], b[5]);
        fill_face(x, y, UPRIGHT_V, TONE_FRONT);
        // its side (v0): u0h0 u1h0 u1h1 u0h1
        x[0] = x[3] = page_x(b[0], b[2]); x[1] = x[2] = page_x(b[1], b[2]);
        y[0] = page_y(b[0], b[2], b[4]); y[1] = page_y(b[1], b[2], b[4]); y[2] = page_y(b[1], b[2], b[5]); y[3] = page_y(b[0], b[2], b[5]);
        fill_face(x, y, UPRIGHT_U, TONE_SIDE);
        // its underside (h0): u0v0 u1v0 u1v1 u0v1
        x[0] = page_x(b[0], b[2]); x[1] = page_x(b[1], b[2]); x[2] = page_x(b[1], b[3]); x[3] = page_x(b[0], b[3]);
        y[0] = page_y(b[0], b[2], b[4]); y[1] = page_y(b[1], b[2], b[4]); y[2] = page_y(b[1], b[3], b[4]); y[3] = page_y(b[0], b[3], b[4]);
        fill_face(x, y, FLAT, TONE_UNDER);
    }
}

// The values eased toward what they are now (about 150 ms).
static int eased[VALUES + MORE];
static u32 eased_ms, eased_set;
static void ease(Look& l) {
    u32 dt = l.ms - eased_ms;
    eased_ms = l.ms;
    int a = !eased_set || dt > 600u ? 256 : (int)((dt * 256u * 7u) >> 10);   // dt / 150 ms, of 256
    if (a > 256) a = 256;
    eased_set = 1;
    for (int i = 0; i < VALUES + MORE; ++i) {
        int target = (i < VALUES ? l.knob[i] : l.more[i - VALUES]) << 8;
        int d = target - eased[i];
        eased[i] += (d * a) >> 8;
        if (d > -256 && d < 256) eased[i] = target;             // the last part of a step is not left hanging
        int v = eased[i] >> 8;
        if (i < VALUES) l.knob[i] = v; else if (i - VALUES != SHAPE && i - VALUES != CHORUS) l.more[i - VALUES] = v;
    }
}
// How far each page's knobs take its tower apart, 0..256 for each of the four: the knob's value; pan away from the
// middle either way; brut's filter the other way round (closed takes it all apart, open leaves it whole). The notes push
// every tower up to half as far again; they settle back as the notes die away. The chorus mode spreads the towers.
static int chorus_eased = 256;
static void paint_sculpture(void* canvas, Look& l) {
    int a[TOWERS][4];
    for (int k = 0; k < 4; ++k) {
        int v = clamp(l.knob[VIEW_VALUE[BRUT][k]], 0, 100);
        a[0][k] = VIEW_VALUE[BRUT][k] == FREQ ? 100 - v : v;
        a[1][k] = clamp(l.more[VIEW_VALUE[FORCE][k] - MV], 0, 100);
        a[2][k] = clamp(l.more[VIEW_VALUE[BARBI][k] - MV], 0, 100);
    }
    int pan = a[1][3] - 50;
    a[1][3] = pan < 0 ? -pan * 2 : pan * 2;
    int push = l.playing >> 8;
    int mode = clamp(l.more[CHORUS], 0, 3) << 8, d = mode - chorus_eased;   // about 150 ms from one mode to the next
    chorus_eased += d > 24 ? 24 : d < -24 ? -24 : d;
    u32 key = (0x811c9dc5u ^ (u32)chorus_eased) * 16777619u;
    for (int t = 0; t < TOWERS; ++t)
        for (int k = 0; k < 4; ++k) {
            int v = (clamp(a[t][k], 0, 100) * 41) >> 4;         // 0..100 -> 0..256
            v += (v * push) >> 9;
            a[t][k] = v > 256 ? 256 : v;
            key = (key ^ (u32)a[t][k]) * 16777619u;
        }
    if (key != pic_key) {
        build_towers(a, chorus_eased);
        draw_towers();
        pic_key = key;
    }
    int w = pic_x1 - pic_x0, h = pic_y1 - pic_y0;
    if (w > 0 && h > 0)
        op1f_paint_block(canvas, pic_x0, pic_y0, w, h, pic + (pic_y0 - PIC_Y) * PIC_W + (pic_x0 - PIC_X), PIC_W, 0);
}

// The help key's page: the way the sound goes, the knobs on each page, the clicks, and what the drawing shows.
static const char* const HELP_LINES[] = {   // the unit's small font: lower case, digits, few signs (no : , ( ))
    "osc+phase - sub noise - hpf - filter - fold - chorus - cmos - pan - drops",
    "",
    "blue click   page - brut force barbi - shift shows pwm noise res env",
    "grey click   env shape   pluck med long hold",
    "red click    chorus      off I II I+II",
    "",
    "osc     pulse at 0 - saw at 100       pwm     the pulse's width",
    "sub     a square one octave down      noise   hiss",
    "filter  low-pass                      res     rings by itself at the top",
    "hpf     high-pass                     env     filter sweep - minus closes",
    "phase   bends the saw - past 50 it rings like hard sync",
    "fold    after the filter the wave folds over - env sweeps it",
    "cmos    two cmos stages in stereo - mixed in to 50 then driven",
    "pan     each note its own place       vintage each voice its own",
    "drops   the sound falls away a moment  snags   the pitch catches and falls",
    "dice    each note its own attack decay and release",
    "drawing a tower a page - knobs slide - split - let out cubes - spread",
    "        brut's filter closed takes it apart - notes push - chorus spreads",
    "snags and drops after genloss by rphljng",
    "t2      the volume envelope is the unit's own",
};
static void paint_help(void* canvas) {
    op1f_paint_text(canvas, 10, 6, "barbie can", WHITE, 2);
    op1f_paint_text(canvas, 340, 12, "help again to go back", GREY, 1);
    for (u32 i = 0; i < sizeof(HELP_LINES) / sizeof(HELP_LINES[0]); ++i) {
        int y = 25 + (int)i * 10;
        op1f_paint_text(canvas, 10, y, HELP_LINES[i], i >= 2u && i < 5u ? KNOB[i == 2u ? 0 : i - 1u] : i + 1u == sizeof(HELP_LINES) / sizeof(HELP_LINES[0]) ? GREY : WHITE, 1);
    }
}

static void paint(void* canvas, u32 where, u32 how, u32 ms, int shifted) {
    if (help_on) { paint_help(canvas); return; }
    Look l;
    for (u32 i = 0; i < (u32)VALUES; ++i) l.knob[i] = heard(where, i, KNOB_START[i]);
    for (u32 i = 0; i < (u32)MORE; ++i) l.more[i] = clamp(more_heard(where, i, MORE_START[i]), 0, MORE_HIGH[i]);
    l.ms = ms;
    ease(l);
    int pg = (int)(page_at < (u32)PAGES ? page_at : 0u), view = shifted ? SHIFTED : pg;

    // The voices: the highest envelope of the ones sounding.
    l.playing = 0;
    u32 clock = block_clock;
    for (u32 i = 0; i < (u32)VOICES; ++i) {
        int e = (clock - seen_block[i]) < 40u ? (int)seen_env[i] : 0;
        if (e > l.playing) l.playing = e;
    }
    // A value just turned: which page and knob, and how long ago.
    int turned_i = page.popup && ms < page.popup_until ? (int)page.popup - 1 : -1;

    paint_sculpture(canvas, l);

    // The page's four values along the top: each name small in its knob's colour, its number beside it in white (in
    // the knob's colour just after a turn).
    for (int k = 0; k < 4; ++k) {
        int v = VIEW_VALUE[view][k];
        int value = v < MV ? l.knob[v] : l.more[v - MV];
        char num[8];
        put_number(num, value, v == ENV);
        int x = COL_X + k * COL_W;
        op1f_paint_text(canvas, x, NAME_Y, VALUE_NAMES[view][k], KNOB[k], 1);
        op1f_paint_text(canvas, x + NUM_DX, NUMBER_Y, num, turned_i == view * 4 + k ? KNOB[k] : WHITE, 2);
    }

    // Bottom left, the blue knob's: the pages side by side, only the one shown white over a blue line (its click steps
    // them), "shift" after them while it is held.
    int tx = COL_X;
    for (int i = 0; i < PAGES; ++i) {
        int w = text_w(PAGE_NAMES[i], 1);
        op1f_paint_text(canvas, tx, FOOT_Y, PAGE_NAMES[i], i == pg && !shifted ? WHITE : GREY, 1);
        if (i == pg) op1f_paint_box(canvas, tx, LINE_Y, w, 2, KNOB[0]);
        tx += w + STATUS_GAP;
    }
    if (shifted) op1f_paint_text(canvas, tx, FOOT_Y, "shift", WHITE, 1);
    // Bottom right, in the knobs' order: env shape over a grey line (white as far as the notes' envelope reaches),
    // the chorus over a red one (both dim while it is off).
    int shape = clamp(l.more[SHAPE], 0, 3), chorus = clamp(l.more[CHORUS], 0, 3);
    int x_shape = 480 - COL_X - 2 * STATUS_W - STATUS_GAP, x_ch = 480 - COL_X - STATUS_W;
    op1f_paint_text(canvas, x_shape, FOOT_Y, SHAPES[shape], WHITE, 1);
    int lit = (STATUS_W * (l.playing >> 8)) >> 8;
    if (lit > STATUS_W) lit = STATUS_W;
    op1f_paint_box(canvas, x_shape, LINE_Y, STATUS_W, 2, KNOB_DARK[2]);
    if (lit > 0) op1f_paint_box(canvas, x_shape, LINE_Y, lit, 2, WHITE);
    op1f_paint_text(canvas, x_ch, FOOT_Y, CHORUSES[chorus], chorus ? WHITE : GREY, 1);
    op1f_paint_box(canvas, x_ch, LINE_Y, STATUS_W, 2, chorus ? KNOB[3] : KNOB_DARK[3]);

    if (how & (u32)OP1F_SHOWN_OFF) centred(canvas, 240, 100, "switched off", KNOB[3], 2);
}

extern "C" void barbiecan_shown(unsigned where, unsigned how) OP1F_NAMED("barbiecan_shown");
extern "C" void barbiecan_shown(unsigned where, unsigned how) {
    shown_where = where;
    shown_how = how;
}

// The blue knob's click steps the page; the other clicks walk env shape, range and chorus. Turns on the brut page
// (and all turns with shift) go on to the unit, which turns its own knobs; on the force page the page takes them.
extern "C" int barbiecan_input(const Op1fInput* e) OP1F_NAMED("barbiecan_input");
extern "C" int barbiecan_input(const Op1fInput* e) {
    if (e->bytes < (u32)INPUT_LEVEL_4) return 0;
    bool click = e->key >= (u32)KEY_CLICK0 && e->key < (u32)(KEY_CLICK0 + KNOBS);
    if (e->what == (u32)OP1F_UP) return (click || e->key == (u32)KEY_HELP) && e->mine ? 1 : 0;
    if (!e->mine || e->mode != 0u) return 0;
    if (e->what == (u32)OP1F_TURN) {
        if (e->key >= (u32)KNOBS) return 0;
        help_on = 0;
        u32 pg = page_at < (u32)PAGES ? page_at : 0u;
        u32 view = e->shift ? (u32)SHIFTED : pg;
        turned = 1u + view * 4u + e->key;
        if (view == (u32)BRUT || view == (u32)SHIFTED) return 0;   // the unit's own knobs: 1-4, and 5-8 with shift
        asked_turn[view - 1u][e->key] = asked_turn[view - 1u][e->key] + e->turn;
        return 1;
    }
    if (e->key == (u32)KEY_HELP && e->what == (u32)OP1F_DOWN) {   // help: this engine's own page of notes, again to close
        help_on = help_on ? 0u : 1u;
        return 1;
    }
    if (click && (e->what == (u32)OP1F_DOWN || e->what == (u32)OP1F_DOWN_SHIFT)) {
        u32 k = e->key - (u32)KEY_CLICK0;
        if (k == 0u) page_at = page_at + 1u >= (u32)PAGES ? 0u : page_at + 1u;
        else clicks[k] = clicks[k] + 1u;
        help_on = 0;
        return 1;
    }
    return 0;
}

// The bundled sound "cracks". A bundled sound's file cannot carry the more values, so they are set here when it has just
// been opened: all eight knobs where cracks.json has them (one step of rounding allowed) and every more value at its start.
// Once set they are no longer at their starts, so nothing here moves them again; a sound saved with its own keeps them.
static const int CRACKS_KNOBS[8] = {47, 23, 45, 65, 40, 13, 2, 2};
static const int CRACKS_MORE[MORE] = {3, 3, 60, 20, 7, 100, 100, 1, 50, 0, 0, 100};
static void open_cracks(u32 riding) {
    for (u32 where = 0; where < 8u; ++where) {
        if (!(riding & (1u << where))) continue;
        int v = 0;
        bool is = true;
        for (u32 i = 0; is && i < 8u; ++i)
            is = op1f_param_get(&op1f_card_barbie_can, ASK, where, i, &v) == 0 && v >= CRACKS_KNOBS[i] - 1 && v <= CRACKS_KNOBS[i] + 1;
        for (u32 i = 0; is && i < (u32)MORE; ++i)
            is = op1f_more_get(&op1f_card_barbie_can, ASK, where, i, &v) == 0 && v == MORE_START[i];
        for (u32 i = 0; is && i < (u32)MORE; ++i) op1f_more_set(&op1f_card_barbie_can, ASK, where, i, CRACKS_MORE[i]);
    }
}

extern "C" void barbiecan_frame(const Op1fFrame* now) OP1F_NAMED("barbiecan_frame");
extern "C" void barbiecan_frame(const Op1fFrame* now) {
    if (now->bytes < (u32)FRAME_LEVEL_4) return;
    if (!page.stood) {
        if (op1f_page_stand_in(&op1f_card_barbie_can, ASK, 0)) page.stood = 1;
        else if (!page.said) {
            page.said = 1;
            op1f_log(2, "../src/main/barbiecan.cpp", 1, "barbie can: the base did not take its page; T1 shows the base's blank page");
        }
    }
    u32 where = shown_where, how = shown_how, ms = now->ms;
    u32 riding = op1f_riding(&op1f_card_barbie_can, ASK);
    bool ours = where < 8u && (riding & (1u << where));
    open_cracks(riding);
    // the log says, now and then, in what order the unit's voices come
    if (block_clock >= page.order_at + 4000u) {
        page.order_at = block_clock;
        op1f_log(3, "../src/main/barbiecan.cpp", 2, "barbie can: %u blocks, %u with the voices in another order than 0 to 5", block_clock, blocks_mixed);
    }
    // the clicks: grey env shape, red chorus (the ochre's does nothing)
    static const u32 CLICK_MORE[KNOBS] = {0u, 0u, (u32)SHAPE, (u32)CHORUS};
    for (u32 k = 2; k < (u32)KNOBS; ++k) {
        u32 c = clicks[k];
        while (page.clicks_done[k] != c) {
            page.clicks_done[k] = page.clicks_done[k] + 1u;
            int v = 0;
            if (ours && op1f_more_get(&op1f_card_barbie_can, ASK, where, CLICK_MORE[k], &v) == 0)
                op1f_more_set(&op1f_card_barbie_can, ASK, where, CLICK_MORE[k], v + 1 > MORE_HIGH[CLICK_MORE[k]] ? 0 : v + 1);
            page.status_until = ms + 2500u;
        }
    }
    // the turns the force and barbi pages took: whole steps of the knob, one a step
    for (u32 pg = 0; pg < 2u; ++pg)
    for (u32 k = 0; k < (u32)KNOBS; ++k) {
        int turn = asked_turn[pg][k];
        int steps = turn >= 0 ? turn >> 10 : -((-turn) >> 10);   // whole steps of the knob; the rest waits
        if (steps == 0) continue;
        asked_turn[pg][k] = asked_turn[pg][k] - steps * STEP_TURN;
        if (!ours) continue;
        int m = VIEW_VALUE[FORCE + pg][k] - MV, value = 0;
        if (op1f_more_get(&op1f_card_barbie_can, ASK, where, (u32)m, &value) == 0)
            op1f_more_set(&op1f_card_barbie_can, ASK, where, (u32)m, clamp(value + steps, 0, MORE_HIGH[m]));
    }
    u32 tn = turned;
    if (tn) { turned = 0; page.popup = tn; page.popup_until = ms + 1500u; }
    if (now->page == &op1f_card_barbie_can && now->canvas != 0 && (how & (u32)OP1F_SHOWN_UP)) paint(now->canvas, where, how, ms, now->shift != 0u);
}
