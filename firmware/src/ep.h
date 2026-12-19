/* SPDX-License-Identifier: GPL-3.0-only */
/* ep.h: the ear trainer's voice. Six notes of a clean two-operator FM tone, a little like an electric piano: the
 * modulator at the note's own frequency, its index bright at the strike and settling soft, so every pitch is clear
 * and the harmonics that make an interval or a chord recognisable are there.
 *
 * Integers only (the chip has no FPU). The main loop calls ep_on / ep_off; the audio ISR calls ep_render. One word
 * per field crosses between them: the main loop sets inc and gate, then bumps trig; the ISR restarts a note when it
 * sees a new trig. */
#pragma once
#include <stdint.h>
#include "sine_table.h"

#define EP_NV 6u

static int32_t ep_sine(uint32_t ph)             /* a full cycle over 2^32 -> -32767..32767, linear between steps */
{
    uint32_t i = ph >> 22, fr = (ph >> 7) & 32767u;
    int32_t a = SINE_TAB[i], b = SINE_TAB[i + 1u];
    return a + (((b - a) * (int32_t)fr) >> 15);
}

typedef struct {
    volatile uint32_t inc, gate, trig, vel;     /* main loop -> ISR */
    uint32_t seen, ph, mph;                     /* ISR only */
    int32_t env, idx, att;
    volatile uint32_t busy;                     /* ISR -> main loop: still sounding */
} ep_voice_t;

typedef struct {
    ep_voice_t v[EP_NV];
    uint8_t note[EP_NV];                        /* main loop: which note each voice has */
    uint32_t age[EP_NV], clock;
} ep_t;

static const uint32_t EP_INC_C9[12] = {         /* MIDI 120..131 (C9..B9) at 44.1 kHz; lower octaves shift right */
    815363807u, 863847862u, 915214929u, 969636441u, 1027294024u, 1088380105u,
    1153098554u, 1221665363u, 1294309365u, 1371273005u, 1452813141u, 1539201906u};
static uint32_t ep_note_inc(uint32_t note) { return EP_INC_C9[note % 12u] >> (10u - note / 12u); }

static void ep_on(ep_t *e, uint32_t note, uint32_t vel)
{
    uint32_t i, pick = EP_NV, oldest = 0;
    if (note > 127u) return;
    for (i = 0; i < EP_NV; i++) if (e->note[i] == note && (e->v[i].gate || e->v[i].busy)) { pick = i; break; }
    if (pick == EP_NV) for (i = 0; i < EP_NV; i++) if (!e->v[i].gate && !e->v[i].busy) { pick = i; break; }
    if (pick == EP_NV)                          /* all busy: the one let go longest ago, else the oldest */
        for (i = 0; i < EP_NV; i++)
            if (pick == EP_NV || (!e->v[i].gate && e->v[pick].gate) ||
                (e->v[i].gate == e->v[pick].gate && e->clock - e->age[i] > oldest)) { pick = i; oldest = e->clock - e->age[i]; }
    e->note[pick] = (uint8_t)note;
    e->age[pick] = ++e->clock;
    e->v[pick].inc = ep_note_inc(note);
    e->v[pick].vel = vel > 127u ? 127u : vel;
    e->v[pick].gate = 1;
    e->v[pick].trig++;
}

static void ep_off(ep_t *e, uint32_t note)
{
    uint32_t i;
    for (i = 0; i < EP_NV; i++) if (e->note[i] == note) e->v[i].gate = 0;
}

static void ep_all_off(ep_t *e)
{
    uint32_t i;
    for (i = 0; i < EP_NV; i++) e->v[i].gate = 0;
}

#define EP_IDX_HI 52000                         /* the strike: about 2.4 rad of modulation */
#define EP_IDX_LO 9000                          /* settled: about 0.4 rad, nearly a sine with a little body */
#define EP_SUSTAIN 9000                         /* the level a held note settles to, Q15 */

static void ep_render(ep_t *e, int32_t *out, uint32_t n, int32_t vol_q15)
{
    uint32_t i, k;
    for (k = 0; k < EP_NV; k++) {
        ep_voice_t *v = &e->v[k];
        uint32_t ph = v->ph, mph = v->mph, inc = v->inc, gate = v->gate;
        int32_t env = v->env, idx = v->idx, att = v->att, amp;
        if (v->trig != v->seen) {               /* a new strike: from the top (the phase runs on: no click) */
            v->seen = v->trig;
            att = 1; idx = EP_IDX_HI;
        }
        if (!att && env < 8 && !gate) { v->busy = 0; v->env = 0; continue; }
        v->busy = 1;
        amp = (int32_t)(v->vel * 100u + 4000u) * vol_q15 >> 15;   /* (velocity: 4000 .. 16700) */
        for (i = 0; i < n; i++) {
            int32_t m, s;
            if (att) { env += 120; if (env >= 32767) { env = 32767; att = 0; } }   /* ~6 ms up */
            else if (gate) { if (env > EP_SUSTAIN) env -= (env - EP_SUSTAIN) >> 14; }   /* ~0.4 s to the sustain */
            else env -= (env >> 11) + 1;        /* let go: ~50 ms */
            if (env < 0) env = 0;
            if (idx > EP_IDX_LO) idx -= (idx - EP_IDX_LO) >> 12;   /* the brightness settles (~0.1 s) */
            mph += inc;
            ph += inc;
            m = ep_sine(mph);
            s = ep_sine(ph + (uint32_t)(m * (idx >> 4)) * 16u);
            s = (int32_t)(((int64_t)s * env) >> 15);
            s = s * amp >> 15;
            out[2u * i] += s;
            out[2u * i + 1u] += s;
        }
        v->ph = ph; v->mph = mph; v->env = env; v->idx = idx; v->att = att;
    }
}
