/* SPDX-License-Identifier: GPL-3.0-only */
/* EAR TRAINER: ear training on the M-VAVE FM-1, in levels. Built on Dinghy (zvenson), on Felucca's platform.
 * The FM-1 plays a question, you answer on its keys, and 8 right out of a round of 10 opens the next level.
 *
 *   INTERVALS  two notes; play the second one. Level 1 is octave or fifth, each level adds an interval until all 12
 *              are in; then they also go down; then both notes sound together (play the top one)
 *   CHORDS     a chord over a root that the screen names and the root's key shows; play the chord from that root (the
 *              notes one at a time or together, in any octave). Major and minor first, then diminished, augmented,
 *              the sevenths, and inversions
 *
 *   PRESETS    the mode (INTERVALS, CHORDS)
 *   KNOB 1     the level, up to the highest one opened (a new round starts)
 *   SEL        hear the question again
 *   PLAY       give up on this one: it plays the answer (counts as a miss)
 *   EDIT       FREE PLAY: the lesson waits and the keys just play; held notes are named (a note, an interval, a
 *              chord and its root). EDIT again: back, and the question plays again
 *   HOME       a new round on this level
 *   OCT- OCT+  the octave of the keys: the question moves with it and plays again; every question stays on the
 *              keys of the octave chosen
 *   MASTER     the volume (platform.c); MIDI CC 7 too
 *   MIDI in    notes from USB or the TRS jack answer like the keys
 *
 * Rules of the road (the chip has no FPU and no libgcc): integers only, no float, no 64-bit division.
 * tests/host.c runs this file on a computer: the screen as a PNG, the sound as a WAV. */
#include <stdint.h>
#define APP_NAME "EAR TRAINER"
static void app_idle(void);
static void clock_rt(uint32_t st);
#define LCD_IDLE app_idle                       /* while the screen's DMA runs: MIDI in (platform.c) */
#define MIDI_RT_HOOK(st) clock_rt(st)           /* clock and transport as they arrive (usb.c, midi_uart.c): kit_clock.h */
#define LCD_MIRROR 1                            /* what is painted also goes to FM-1 Mirror: kit_mirror.h */
#include "platform.c"
#if BOARD_SMK37
#include "smk_wheel.h"
#endif

/* ---- the sound (runs in the audio ISR: keep it short, no flash, no screen) */
#include "ep.h"
static ep_t ep;

static void app_tick(uint32_t tick, uint32_t ofs) { (void)tick; (void)ofs; }   /* (the rhythm mode will count here) */
#define CLOCK_TICK(tick, ofs) app_tick(tick, ofs)
#include "kit_clock.h"

static void play(uint32_t note, uint32_t vel);
static void stop(uint32_t note);
static void all_off(void);
#define MIDI_NOTE(on, note, vel) ((on) ? play(note, vel) : stop(note))
#define MIDI_PANIC() all_off()
#include "kit_midi.h"

static void app_audio(int32_t *out, uint32_t n)
{
    clock_audio(n);
    ep_render(&ep, out, n, midi_vol_q15());
}

/* ---- what survives a power-off */
#define SET_VER 1u                              /* (our own store: STORE_MAGIC "EART") */
enum { M_INTERVALS, M_CHORDS, M_N };
static struct {
    uint8_t ver, oct, mode, pad;
    uint8_t level[4], open[4], best[4];         /* per mode: the level played, the highest opened, the best streak */
} set, SET_DEFAULT = {SET_VER, 0, M_INTERVALS, 0, {1, 1, 1, 1}, {1, 1, 1, 1}, {0, 0, 0, 0}};

/* ---- the lessons */
#define ROUND 10u                               /* questions in a round */
#define PASS 8u                                 /* right answers that open the next level */

static const char *const IV_NAME[13] = {"UNISON", "MINOR 2ND", "MAJOR 2ND", "MINOR 3RD", "MAJOR 3RD", "PERFECT 4TH",
                                        "TRITONE", "PERFECT 5TH", "MINOR 6TH", "MAJOR 6TH", "MINOR 7TH", "MAJOR 7TH", "OCTAVE"};
static const uint8_t IV_ORDER[12] = {12, 7, 5, 4, 3, 9, 2, 10, 8, 11, 1, 6};   /* the order they join, easiest first */
#define IV_LEVELS 13u                           /* 1..11 adds one each (going up), 12 all up and down, 13 together */

typedef struct { const char *name, *abbr; uint8_t n, iv[4]; } chord_t;
static const chord_t CHORD[8] = {
    {"MAJOR", "MAJ", 3, {0, 4, 7}}, {"MINOR", "MIN", 3, {0, 3, 7}},
    {"DIMINISHED", "DIM", 3, {0, 3, 6}}, {"AUGMENTED", "AUG", 3, {0, 4, 8}},
    {"DOMINANT 7TH", "7", 4, {0, 4, 7, 10}}, {"MAJOR 7TH", "MAJ7", 4, {0, 4, 7, 11}},
    {"MINOR 7TH", "MIN7", 4, {0, 3, 7, 10}}, {"HALF-DIM 7TH", "M7B5", 4, {0, 3, 6, 10}}};
static const struct { uint8_t mask, inv; const char *what; } CH_LEVEL[] = {   /* mask: which chords; inv: inverted too */
    {0x03, 0, "MAJOR OR MINOR"}, {0x07, 0, "+ DIMINISHED"}, {0x0F, 0, "+ AUGMENTED"},
    {0x13, 0, "MAJ, MIN OR DOM 7TH"}, {0x70, 0, "THE THREE 7THS"}, {0x7F, 0, "ALL SEVEN"},
    {0x0F, 1, "TRIADS, INVERTED"}, {0xFF, 1, "ALL, INVERTED"}};
#define CH_LEVELS (sizeof CH_LEVEL / sizeof CH_LEVEL[0])

static uint32_t levels(uint32_t mode) { return mode == M_CHORDS ? CH_LEVELS : IV_LEVELS; }

static uint32_t ear_rng = 0x2545F491u;
static uint32_t rnd(uint32_t n)                 /* 0..n-1 (xorshift; n small: the modulo's bias is nothing here) */
{
    ear_rng ^= ear_rng << 13; ear_rng ^= ear_rng >> 17; ear_rng ^= ear_rng << 5;
    return n ? ear_rng % n : 0u;
}

/* ---- the question being asked */
enum { S_START, S_ASK, S_WAIT, S_RESULT, S_ROUND };
static struct {
    uint32_t state, t;                          /* what we are doing, and when it moves on (fm1_ms) */
    uint32_t root, target, iv, dir, together;   /* INTERVALS: root, the note to play, semitones, 1 = down, 1 = harmonic */
    uint32_t chord, inv, notes[4], n;           /* CHORDS: which, the inversion, the notes as played */
    uint32_t got;                               /* CHORDS: the pitch classes played so far (bits, from the root) */
    uint32_t right, last;                       /* the answer: 1 right; last = 1 + the interval / chord asked last */
    uint32_t q, score, streak;                  /* question in the round (0..ROUND-1), right so far, in a row */
    uint16_t marks;                             /* the round's answers: bit q set = right */
    uint32_t up;                                /* S_ROUND: 1 the round opened a new level */
    uint32_t paused, left;                      /* FREE PLAY (EDIT): the lesson waits; left = ms it had to go */
} g;
#ifdef DINGHY_HOST
#include <stdio.h>
#include <stdlib.h>
#endif
static uint32_t base_note(void) { return (uint32_t)(53 + 12 * (int8_t)set.oct); }   /* key 0 = F3 at OCT 0 */

/* the player: notes at given times, from the main loop (a question, or its answer after a miss) */
typedef struct { uint32_t t; uint8_t note, on; } pev_t;
static pev_t pq[24];
static uint32_t pq_n, pq_t0;
static uint8_t pl_held[128];                    /* the player's notes sounding (so a key's note-off leaves them) */
static void pq_add(uint32_t t, uint32_t note, uint32_t len)
{
    if (pq_n + 2u > sizeof pq / sizeof pq[0]) return;
    pq[pq_n].t = t; pq[pq_n].note = (uint8_t)note; pq[pq_n++].on = 1;
    pq[pq_n].t = t + len; pq[pq_n].note = (uint8_t)note; pq[pq_n++].on = 0;
}
static uint32_t pq_end(void)                    /* ms after the start when the last note ends */
{
    uint32_t i, e = 0;
    for (i = 0; i < pq_n; i++) if (pq[i].t > e) e = pq[i].t;
    return e;
}
static void pq_start(void) { pq_t0 = fm1_ms; }
static void pq_stop(void)
{
    uint32_t i;
    for (i = 0; i < 128u; i++) if (pl_held[i]) { pl_held[i] = 0; ep_off(&ep, i); }
    pq_n = 0;
}
static void pq_poll(void)
{
    uint32_t i, j, now = fm1_ms - pq_t0;
    for (i = j = 0; i < pq_n; i++) {
        if (pq[i].t <= now) {
            if (pq[i].on) { ep_on(&ep, pq[i].note, 90); pl_held[pq[i].note] = 1; }
            else if (pl_held[pq[i].note]) { pl_held[pq[i].note] = 0; ep_off(&ep, pq[i].note); }
        } else pq[j++] = pq[i];
    }
    pq_n = j;
}

static void queue_question(void)                /* the question's notes into the player */
{
    uint32_t i;
    pq_stop();
#ifdef DINGHY_HOST
    printf("%6u ms  asks: root %u target %u\n", fm1_ms, g.root, g.target);
#endif
    if (set.mode == M_CHORDS) {
        pq_add(0, g.root, 450);                 /* the root alone, then the chord */
        for (i = 0; i < g.n; i++) pq_add(650, g.notes[i], 1500);
    } else if (g.together) {
        pq_add(0, g.root, 1400); pq_add(0, g.target, 1400);
    } else {
        pq_add(0, g.root, 650); pq_add(750, g.target, 900);
    }
    pq_start();
}
static void queue_answer(void)                  /* after a miss: what it was */
{
    uint32_t i;
    pq_stop();
    if (set.mode == M_CHORDS) {
        for (i = 0; i < g.n; i++) pq_add(150u * i, g.notes[i], 600);   /* rolled, then together */
        for (i = 0; i < g.n; i++) pq_add(150u * g.n + 200u, g.notes[i], 1200);
    } else {
        pq_add(0, g.root, 500); pq_add(550, g.target, 900);
    }
    pq_start();
}

static void new_question(void)
{
    uint32_t lv = set.level[set.mode], base = base_note(), pick, i;
    if (set.mode == M_CHORDS) {
        uint32_t mask = CH_LEVEL[lv - 1u].mask, cands[8], nc = 0;
        for (i = 0; i < 8u; i++) if (mask >> i & 1u && (nc < 2u || i + 1u != g.last)) cands[nc++] = i;
        if (!nc) cands[nc++] = 0;
        pick = cands[rnd(nc)];
        g.chord = pick; g.last = pick + 1u; g.n = CHORD[pick].n;
        g.inv = CH_LEVEL[lv - 1u].inv ? 1u + rnd(g.n - 1u) : 0u;
        g.root = base + 2u + rnd(10);           /* (root F#3..D#4 at OCT 0: the chord and its inversions in reach) */
        for (i = 0; i < g.n; i++) g.notes[i] = g.root + CHORD[pick].iv[i] + (i < g.inv ? 12u : 0u);
        g.got = 0;
#ifdef DINGHY_HOST
        printf("%6u ms  Q%u: %s root %u inv %u\n", fm1_ms, g.q + 1u, CHORD[pick].name, g.root, g.inv);
#endif
    } else {
        uint32_t n = lv <= 11u ? lv + 1u : 12u, iv;
        do { iv = IV_ORDER[rnd(n)]; } while (n > 2u && iv + 1u == g.last);
        g.iv = iv; g.last = iv + 1u;
        g.dir = lv == 12u ? rnd(2) : 0u;
        g.together = lv >= 13u;
        if (g.dir) { g.root = base + iv + rnd(27u - iv); g.target = g.root - iv; }
        else { g.root = base + rnd(27u - iv); g.target = g.root + iv; }
#ifdef DINGHY_HOST
        printf("%6u ms  Q%u: %s %s root %u target %u\n", fm1_ms, g.q + 1u, IV_NAME[iv], g.dir ? "down" : g.together ? "together" : "up",
               g.root, g.target);
#endif
    }
    g.state = S_ASK;
    queue_question();
    g.t = fm1_ms + pq_end();
}

static void new_round(void)
{
    g.q = g.score = 0; g.marks = 0; g.last = 0;
    pq_stop();
    g.state = S_START;
    g.t = fm1_ms + 900u;
}

static void answer(uint32_t right)
{
    if (g.state != S_WAIT && g.state != S_ASK) return;
    g.right = right;
    if (right) { g.score++; g.streak++; g.marks |= (uint16_t)(1u << g.q); }
    else g.streak = 0;
    if (g.streak > set.best[set.mode]) set.best[set.mode] = (uint8_t)(g.streak > 255u ? 255u : g.streak);
    g.state = S_RESULT;
    if (right) { pq_stop(); g.t = fm1_ms + 1300u; }
    else { queue_answer(); g.t = fm1_ms + pq_end() + 900u; }   /* (the wrong note still sounds while it is held) */
}

static void key_answer(uint32_t note)           /* a key (or a MIDI note) pressed: is it the answer? */
{
    if (g.paused) return;
    if (g.state != S_WAIT && g.state != S_ASK) return;
    if (set.mode == M_CHORDS) {
        uint32_t pc = (note + 120u - g.root) % 12u, want = 0, i, cnt = 0;
        for (i = 0; i < g.n; i++) want |= 1u << (CHORD[g.chord].iv[i] % 12u);
        g.got |= 1u << pc;
        if (!(want >> pc & 1u)) { answer(0); return; }
        for (i = 0; i < 12u; i++) cnt += g.got >> i & 1u;
        if (cnt == g.n) answer(1);
        return;
    }
    if (note == g.root) return;                 /* (the root again: free, to find your bearings) */
    answer(note == g.target);
}

/* ---- notes: the keys and MIDI in sound, and answer */
static uint8_t held[128];
static uint32_t free_last = 255;                /* FREE PLAY: the last note pressed */
static void play(uint32_t note, uint32_t vel)
{
    if (note > 127u || !vel) return;
    free_last = note;
    held[note] = 1;
    ep_on(&ep, note, vel);
    key_answer(note);
}
static void stop(uint32_t note)
{
    if (note > 127u) return;
    held[note] = 0;
    if (!pl_held[note]) ep_off(&ep, note);
}
static void all_off(void)
{
    uint32_t i;
    for (i = 0; i < 128u; i++) held[i] = 0;
    pq_stop();
    ep_all_off(&ep);
}
static int quiet(void)
{
    uint32_t i;
    for (i = 0; i < EP_NV; i++) if (ep.v[i].gate || ep.v[i].busy) return 0;
    return !pq_n;
}

#include "kit_link.h"                           /* (the encoders come through it) */
#include "kit_mirror.h"                         /* FM-1 Mirror: the screen on a computer */
#define BACKUP_STOP() (all_off(), clock_stop())
#include "kit_backup.h"                         /* the backup page: settings to a file and back */

static void set_check(void)
{
    uint32_t m;
    if ((int8_t)set.oct < -2 || (int8_t)set.oct > 2) set.oct = 0;
    if (set.mode >= M_N) set.mode = M_INTERVALS;
    for (m = 0; m < M_N; m++) {
        if (set.open[m] < 1u || set.open[m] > levels(m)) set.open[m] = 1;
        if (set.level[m] < 1u || set.level[m] > set.open[m]) set.level[m] = set.open[m];
    }
}
static void set_load(void)
{
    if (settings_load(&set, sizeof set) || set.ver != SET_VER) set = SET_DEFAULT;
    set_check();
}

/* ---- the screen */
#define C_BG C_BLACK
#define C_ACC RGB(120, 200, 255)
#define C_TXT RGB(210, 214, 228)
#define C_FAINT RGB(96, 102, 128)
#define C_YES RGB(70, 220, 120)
#define C_NO RGB(250, 90, 80)
#define C_GOLD RGB(250, 200, 60)
static const uint16_t RAINBOW[7] = {RGB(240, 70, 70), RGB(250, 150, 50), RGB(245, 215, 60), RGB(90, 210, 100),
                                    RGB(70, 170, 240), RGB(120, 110, 240), RGB(200, 100, 230)};
static uint16_t level_colour(uint32_t lv) { return RAINBOW[(lv - 1u) % 7u]; }

static char *put(char *p, const char *a) { while (*a) *p++ = *a++; *p = 0; return p; }
static char *put_u(char *p, uint32_t v)
{
    char b[10];
    uint32_t n = 0;
    do { b[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *p++ = b[--n];
    *p = 0;
    return p;
}
static char *put_note(char *p, uint32_t note)
{
    static const char *const NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    p = put(p, NAME[note % 12u]);
    return put_u(p, note / 12u - 1u);
}
static void big_text(uint32_t y, const char *s, uint16_t c)   /* FONT_L if it fits, else FONT_S */
{
    if (text_w(&FONT_L, s) <= 232) draw_text_box(0, y, 240, &FONT_L, s, c, 1);
    else { lcd_fill(0, y, 240, 32, C_BG); draw_text_box(0, y + 8u, 240, &FONT_S, s, c, 1); }
}
static void box(uint32_t y, uint32_t h) { lcd_fill(0, y, 240, h, C_BG); }

static void draw_head(void)                     /* the name over a strip of the level's colours */
{
    uint32_t i;
    lcd_fill(0, 0, 240, 240, C_BG);
    cv_begin(240, 40, C_BG);
    cv_text((240 - text_w(&FONT_L, APP_NAME)) / 2, 2, &FONT_L, APP_NAME, C_TXT);
    for (i = 0; i < 7u; i++) cv_rect(8 + (int32_t)i * 32, 36, 32, 4, RAINBOW[i]);
    cv_blit(0, 0);
}

static void draw_mode(void)                     /* the mode and the level */
{
    char s[40], *p;
    uint32_t lv = set.level[set.mode], n = levels(set.mode);
    box(44, 56);
    draw_text_box(0, 44, 240, &FONT_S, set.mode == M_CHORDS ? "CHORDS" : "INTERVALS", C_ACC, 1);
    p = put(s, "LEVEL "); p = put_u(p, lv); p = put(p, " OF "); put_u(p, n);
    draw_text_box(0, 62, 240, &FONT_S, s, level_colour(lv), 1);
    if (set.mode == M_CHORDS) put(s, CH_LEVEL[lv - 1u].what);
    else if (lv <= 11u) {
        p = put(s, lv == 1u ? "OCTAVE OR 5TH" : "+ ");
        if (lv > 1u) {
            const char *nm = IV_NAME[IV_ORDER[lv]];
            put(p, nm);
        }
    } else put(s, lv == 12u ? "ALL, UP AND DOWN" : "ALL, TOGETHER");
    draw_text_box(0, 80, 240, &FONT_S, s, C_FAINT, 1);
}

static uint32_t free_sig(void)                  /* what FREE PLAY shows depends on: the held notes and the last one */
{
    uint32_t i, h = free_last;
    for (i = 0; i < 128u; i++) if (held[i]) h = h * 31u + i + 1u;
    return h;
}
static void draw_free(void)                     /* FREE PLAY: name what is played (a note, an interval, a chord) */
{
    char s[40], *p;
    uint32_t i, lo = 255, hi = 0, n = 0, pcs = 0, r, c, k;
    for (i = 0; i < 128u; i++) if (held[i]) { if (lo == 255u) lo = i; hi = i; n++; }
    if (n >= 2u) for (i = lo; i <= hi; i++) if (held[i]) pcs |= 1u << ((i - lo) % 12u);
    s[0] = 0;
    if (n == 2u && hi - lo <= 12u) {            /* an interval */
        big_text(110, IV_NAME[hi - lo], C_ACC);
        p = put_note(s, lo); p = put(p, " TO "); put_note(p, hi);
    } else if (n >= 3u) {                       /* a chord: try each held pitch class as the root */
        for (r = 0; r < 12u; r++) {
            uint32_t rot, want;
            if (!(pcs >> r & 1u)) continue;
            rot = ((pcs >> r) | (pcs << (12u - r))) & 0xFFFu;
            for (c = 0; c < 8u; c++) {
                for (want = 0, k = 0; k < CHORD[c].n; k++) want |= 1u << CHORD[c].iv[k];
                if (want == rot) {
                    big_text(110, CHORD[c].name, C_ACC);
                    p = put(s, "ROOT "); p = put_note(p, lo + r); p[-1] = 0;   /* (the root's name, no octave) */
                    if (r) put(p - 1, " INVERTED");
                    goto shown;
                }
            }
        }
        big_text(110, "...", C_ACC);
    } else if (free_last < 128u) {
        put_note(s, free_last);
        big_text(110, s, C_ACC);
        put(s, "HOLD 2 OR MORE TO NAME THEM");
    } else big_text(110, "FREE PLAY", C_ACC);
shown:
    if (!s[0]) put(s, "PLAY ANYTHING");
    draw_text_box(0, 150, 240, &FONT_S, s, C_FAINT, 1);
}

static void draw_prompt(void)                   /* the question, or how it went */
{
    char s[40], *p;
    box(104, 70);
    if (g.paused) { draw_free(); return; }
    switch (g.state) {
    case S_START:
        big_text(110, "LISTEN...", C_TXT);
        draw_text_box(0, 150, 240, &FONT_S, g.q ? "" : "A NEW ROUND", C_FAINT, 1);
        break;
    case S_ASK:
    case S_WAIT:
        if (set.mode == M_CHORDS) {
            p = put(s, "ROOT "); put_note(p, g.root);
            big_text(110, s, C_TXT);
            draw_text_box(0, 150, 240, &FONT_S, g.state == S_ASK ? "LISTEN..." : "PLAY THE CHORD", C_ACC, 1);
        } else {
            big_text(110, "?", C_TXT);
            draw_text_box(0, 150, 240, &FONT_S,
                          g.state == S_ASK ? "LISTEN..." : g.together ? "PLAY THE TOP NOTE" : "PLAY THE 2ND NOTE", C_ACC, 1);
        }
        break;
    case S_RESULT:
        if (set.mode == M_CHORDS) {
            big_text(110, CHORD[g.chord].name, g.right ? C_YES : C_NO);
            if (g.inv) { p = put(s, g.right ? "YES! " : "IT WAS THIS. "); p = put(p, g.inv == 1u ? "1ST" : g.inv == 2u ? "2ND" : "3RD"); put(p, " INVERSION"); }
            else put(s, g.right ? "YES!" : "IT WAS THIS ONE");
        } else {
            big_text(110, IV_NAME[g.iv], g.right ? C_YES : C_NO);
            if (g.right) put(s, "YES!");
            else { p = put(s, "IT WAS "); put_note(p, g.target); }
        }
        draw_text_box(0, 150, 240, &FONT_S, s, g.right ? C_YES : C_NO, 1);
        break;
    case S_ROUND:
        p = put_u(s, g.score); p = put(p, " OUT OF "); put_u(p, ROUND);
        big_text(110, s, g.score >= PASS ? C_YES : C_TXT);
        if (g.up) put(s, "LEVEL UP!");
        else if (g.score >= PASS) put(s, "PASSED. KNOB 1 FOR MORE");
        else { p = put(s, "NEED "); p = put_u(p, PASS); put(p, ". AGAIN!"); }
        draw_text_box(0, 150, 240, &FONT_S, s, g.up ? C_GOLD : C_FAINT, 1);
        break;
    }
}

static void draw_dots(void)                     /* the round: a square a question, green right, red missed */
{
    uint32_t i;
    cv_begin(240, 16, C_BG);
    for (i = 0; i < ROUND; i++) {
        int32_t x = 15 + (int32_t)i * 22;
        uint16_t c = i < g.q || (i == g.q && (g.state == S_RESULT || g.state == S_ROUND))
                         ? (g.marks >> i & 1u ? C_YES : C_NO)
                         : i == g.q ? C_TXT : RGB(44, 48, 70);
        cv_rect(x, 2, 14, 12, c);
    }
    cv_blit(0, 182);
}

static void draw_status(void)
{
    char s[40], *p;
    int32_t oct = (int8_t)set.oct;
    p = put(s, "STREAK "); p = put_u(p, g.streak);
    p = put(p, "  BEST "); p = put_u(p, set.best[set.mode]);
    p = put(p, "  OCT"); *p++ = oct < 0 ? '-' : '+'; *p++ = (char)('0' + (oct < 0 ? -oct : oct)); *p = 0;
    draw_text_box(0, 204, 240, &FONT_S, s, C_FAINT, 1);
    draw_text_box(0, 222, 240, &FONT_S, g.paused ? "EDIT = BACK TO THE LESSON" : "SEL AGAIN PLAY SHOW EDIT FREE", RGB(64, 70, 96), 1);
}

/* ---- MIDI in: from the main loop, and from app_idle while the screen draws (idle_ok) */
static uint32_t idle_ok;
static void app_idle(void)
{
    if (idle_ok) midi_poll(1);
}

static void app_main(void)
{
    uint32_t prev = 0, k, t_change = 0, dirty = 0, drawn = ~0u, mode_drawn = ~0u, status_drawn = ~0u;
    uint8_t keyheld[27] = {0};                  /* the note each key plays */
    ep_all_off(&ep);
    set_load();
    clk_tempo = 120;
    link_set(0);
    ear_rng ^= fm1_ms * 2654435761u;
    new_round();
    draw_head();

    for (;;) {
        uint32_t keys, down, up, rel, b, lit = 0, st;
        int32_t oct = (int8_t)set.oct, e;
        uint32_t base = base_note(), restart = 0;
        if (mirror_poll()) { draw_head(); drawn = mode_drawn = status_drawn = ~0u; }
        if (backup_poll()) { platform_poll(); continue; }
        platform_poll();
        clock_poll();

        keys = fm1_in.notes;                    /* bit k: key k (0 = F3 .. 26 = G5 at OCT 0) */
        down = keys & ~prev;
        up = prev & ~keys;
        prev = keys;
        if (down) ear_rng ^= fm1_ms * 0x9E3779B9u ^ down;   /* (the player's timing stirs the questions) */
        for (k = 0; k < 27u; k++) {
#if BOARD_SMK37
            uint32_t vel = fm1_in.key_vel[SMK_KEY_F3 + k];
#else
            uint32_t vel = 100;
#endif
            if (down >> k & 1u) { keyheld[k] = (uint8_t)(base + k); key_note(1, keyheld[k], vel); }
            if (up >> k & 1u) key_note(0, keyheld[k], 0);
        }

        b = fm1_input_edges(&rel);
        if (b & (1u << BTN_OCT_DOWN) && oct > -2) { set.oct = (uint8_t)(oct - 1); dirty = 1; t_change = fm1_ms; restart = 2; }
        if (b & (1u << BTN_OCT_UP) && oct < 2) { set.oct = (uint8_t)(oct + 1); dirty = 1; t_change = fm1_ms; restart = 2; }
        if ((e = link_enc_take(ENC_PRESETS)) != 0) {   /* the mode */
            set.mode = (uint8_t)(((int32_t)set.mode + (e > 0 ? 1 : M_N - 1)) % M_N);
            dirty = 1; t_change = fm1_ms; restart = 1;
        }
        if ((e = link_enc_take(ENC_KNOB1)) != 0) {     /* the level, up to the highest opened */
            int32_t c = (int32_t)set.level[set.mode] + (e > 0 ? 1 : -1);
            if (c < 1) c = 1;
            if (c > set.open[set.mode]) c = set.open[set.mode];
            if ((uint32_t)c != set.level[set.mode]) { set.level[set.mode] = (uint8_t)c; dirty = 1; t_change = fm1_ms; restart = 1; }
        }
        if (b & (1u << BTN_EDIT)) {             /* FREE PLAY: the lesson waits, the keys just play */
            if (!g.paused) {
                g.paused = 1; free_last = 255;
                g.left = (int32_t)(g.t - fm1_ms) > 0 ? g.t - fm1_ms : 0u;
                pq_stop();
            } else {
                g.paused = 0;
                if (g.state == S_ASK || g.state == S_WAIT) {   /* back: the question again */
                    if (set.mode == M_CHORDS) g.got = 0;
                    queue_question(); g.state = S_ASK; g.t = fm1_ms + pq_end();
                } else g.t = fm1_ms + (g.left > 1500u ? 1500u : g.left);
            }
        }
        if (b & (1u << BTN_HOME)) { restart = 1; g.paused = 0; }
        if (b & (1u << BTN_SEL) && !g.paused && (g.state == S_WAIT || g.state == S_ASK)) {   /* again */
            queue_question(); g.state = S_ASK; g.t = fm1_ms + pq_end();
            if (set.mode == M_CHORDS) g.got = 0;
        }
        if (b & (1u << BTN_PLAY) && !g.paused) answer(0);    /* show me (a miss) */
        if (restart == 1u) { all_off(); g.paused = 0; new_round(); mode_drawn = ~0u; }
        else if (restart == 2u && (g.state == S_ASK || g.state == S_WAIT)) {   /* the same question, in the new octave */
            uint32_t i, nb = base_note();
            int32_t d = (int32_t)nb - (int32_t)base;
            all_off();
            g.root = (uint32_t)((int32_t)g.root + d); g.target = (uint32_t)((int32_t)g.target + d);
            for (i = 0; i < g.n; i++) g.notes[i] = (uint32_t)((int32_t)g.notes[i] + d);
            if (set.mode == M_CHORDS) g.got = 0;
            if (!g.paused) { queue_question(); g.state = S_ASK; g.t = fm1_ms + pq_end(); }   /* (paused: it plays on the way back) */
        }

        midi_poll(0);
        pq_poll();

        if (!g.paused) switch (g.state) {       /* the lesson moves on */
        case S_START:
            if ((int32_t)(fm1_ms - g.t) >= 0) new_question();
            break;
        case S_ASK:
            if ((int32_t)(fm1_ms - g.t) >= 0) g.state = S_WAIT;
            break;
#ifdef DINGHY_HOST
        case S_WAIT:                            /* EAR_AUTO=N (host only): a player who answers 0.5 s later, wrong every Nth */
            {
                static const char *ea;
                static uint32_t asked;
                if (!ea) ea = getenv("EAR_AUTO") ? getenv("EAR_AUTO") : "";
                if (*ea && fm1_ms - (g.t) > 500u) {
                    uint32_t nth = (uint32_t)atoi(ea), i, wrong = nth && ++asked % nth == 0u;
                    if (set.mode == M_CHORDS) {
                        for (i = 0; i < g.n; i++) { uint32_t nt = g.notes[i] + (wrong && i == 1u ? 1u : 0u); play(nt, 100); stop(nt); }
                    } else { uint32_t nt = g.target + (wrong ? 1u : 0u); play(nt, 100); stop(nt); }
                }
            }
            break;
#endif
        case S_RESULT:
            if ((int32_t)(fm1_ms - g.t) >= 0) {
                if (++g.q < ROUND) new_question();
                else {
                    uint32_t m = set.mode;
                    g.up = 0;
                    if (g.score >= PASS && set.level[m] == set.open[m] && set.open[m] < levels(m)) {
                        set.open[m]++; set.level[m]++; g.up = 1; mode_drawn = ~0u;
                    }
                    g.q = ROUND - 1u;
                    g.state = S_ROUND; g.t = fm1_ms + 3000u;
                    dirty = 1; t_change = fm1_ms;
                }
            }
            break;
        case S_ROUND:
            if ((int32_t)(fm1_ms - g.t) >= 0) { new_round(); mode_drawn = ~0u; }
            break;
        }

        /* the lights: the root's key while a question waits; OCT as usual */
        oct = (int8_t)set.oct;
        base = base_note();
        if (!g.paused && (g.state == S_WAIT || g.state == S_ASK) && g.root >= base && g.root < base + 27u) lit |= 1u << (g.root - base);
        for (k = 0; k < 27u; k++) {             /* (the dim layer is its own: set off as well as on, or it stays lit) */
            uint32_t on = held[(base + k) & 127u];
            fm1_led_key(KEY_LED(k), (int)on);
            fm1_led_key_glow(KEY_LED(k), !on && (lit >> k & 1u));
        }
        fm1_led_key(BTN_OCT_DOWN, oct < 0);
        fm1_led_key(BTN_OCT_UP, oct > 0);
        fm1_led_key(BTN_SEL, g.state == S_WAIT && !g.paused);
        fm1_led_key(BTN_PLAY, g.state == S_WAIT && !g.paused);
        fm1_led_key(BTN_EDIT, g.paused);
#if BOARD_SMK37
        padled_flush();
#endif

        idle_ok = 1;                            /* the drawing below may read MIDI meanwhile (LCD_IDLE) */
        if ((st = set.mode | (uint32_t)set.level[set.mode] << 4) != mode_drawn) { mode_drawn = st; draw_mode(); }
        if ((st = (g.state | g.q << 4 | g.right << 9 | g.score << 10 | g.up << 15 | g.marks << 16) ^ (g.paused ? free_sig() * 2654435761u | 1u << 31 : 0u)) != drawn) {
            drawn = st; draw_prompt(); draw_dots();
        }
        if ((st = g.streak | (uint32_t)set.best[set.mode] << 8 | (uint32_t)(oct + 2) << 16 | g.paused << 20) != status_drawn) { status_drawn = st; draw_status(); }
        idle_ok = 0;

        if (dirty && quiet() && fm1_ms - t_change > 2000u) {
            set_check();
            settings_save(&set, sizeof set);
            dirty = 0;
        }
    }
}
