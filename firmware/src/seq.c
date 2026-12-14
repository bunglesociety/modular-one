/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Keyboard, scale, arpeggiator, sequencer and transport. Runs in the audio
 * ISR, once per CTL-sample block, and ends in trk_note_on / trk_note_off:
 * engines never see where a note came from.
 * Three tracks, one transport: every track's pattern loops on its own LEN / DIV /
 * SWING / GATE (polymeter). The keys play the selected track; MIDI channel 1 too (Modular One),
 * channels 2..3 play parts 2..3, any other channel the selected track. A note into an armed track (song.rec) while
 * the transport runs is recorded into its pattern, quantised to its (swung) steps, with its
 * held length as TIE steps (rec_note, rec_hold, rec_release). */
static uint32_t song_beat_acc;                       /* 0.5.3: samples into the beat (CLK INT) */
static uint8_t song_beat_on;                         /* the PLAY LED: the first quarter of the beat */
static const uint16_t SCALE_MASK[] = {
    0xFFF,                                   /* CHR */
    (1 << 0) | (1 << 2) | (1 << 4) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 11),   /* MAJ */
    (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 8) | (1 << 10),   /* MIN */
    (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 10),   /* DOR */
    (1 << 0) | (1 << 2) | (1 << 4) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 10),   /* MIX */
    (1 << 0) | (1 << 2) | (1 << 4) | (1 << 7) | (1 << 9),                          /* PEN */
    (1 << 0) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 10),                         /* MPEN */
    (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 8) | (1 << 11),   /* HARM */
    (1 << 0) | (1 << 1) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 8) | (1 << 10),   /* PHRY */
    (1 << 0) | (1 << 2) | (1 << 4) | (1 << 6) | (1 << 7) | (1 << 9) | (1 << 11),   /* LYD */
    (1 << 0) | (1 << 1) | (1 << 3) | (1 << 5) | (1 << 6) | (1 << 8) | (1 << 10),   /* LOC */
    (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 11),   /* MEL (ascending) */
    (1 << 0) | (1 << 3) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 10),              /* BLUES (minor) */
    (1 << 0) | (1 << 2) | (1 << 4) | (1 << 6) | (1 << 8) | (1 << 10),              /* WHOLE */
    (1 << 0) | (1 << 1) | (1 << 3) | (1 << 4) | (1 << 6) | (1 << 7) | (1 << 9) | (1 << 10), /* DIMHW */
    (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 6) | (1 << 8) | (1 << 9) | (1 << 11), /* DIMWH */
};

#define KB_SILENT 255u
static uint32_t kb_prev;
static uint8_t kb_note[27], kb_trk[27];  /* per key: the note it started and on which track */
static uint8_t last_note = 60;
static void sk_put(uint32_t note, uint32_t vel);    /* the sketchbook (below) */
static volatile uint8_t transport_req;   /* 1 start, 2 stop (from the UI) */
static volatile uint8_t panic_req;       /* bit per track: release every sounding note (preset / engine change) */
static volatile uint8_t clock_lost;      /* an external clock (G_CLOCK 1 USB, 2 TRS) stopped coming: the play stopped
                                          * (the UI says so) */

/* External MIDI clock (Felucca 1.8, midi_clock.c). The clock advances exact quarter notes; sequencer / ARP
 * periods are whole samples. Carry the fractional difference instead of accumulating floor() error each step.
 * Separate carries keep the polymeter and each ARP rate. */
#define MIDI_CLOCK_GRID 24000u                    /* fixed units per quarter, divisible by every DIV denominator */
typedef struct { uint32_t remainder; } midi_grid_t;
static midi_grid_t midi_seq_grid[NTRK], midi_arp_grid[NPART];
static void midi_grid_reset(void)
{
    uint32_t i;
    for (i = 0; i < NTRK; i++)
        midi_seq_grid[i].remainder = 0;
    for (i = 0; i < NPART; i++)
        midi_arp_grid[i].remainder = 0;
}
static __attribute__((noinline)) uint32_t midi_grid_advance(midi_grid_t *g, uint32_t n, uint32_t div)
{
    uint32_t quarter = beat_samples();
    quarter = (quarter / DIV_DEN[div % 6u]) * DIV_DEN[div % 6u];
    /* n <= GRID/2 and quarter <= 66150: the numerator fits a uint32_t */
    uint32_t numerator = n * quarter + g->remainder;
    uint32_t samples = numerator / MIDI_CLOCK_GRID;
    g->remainder = numerator % MIDI_CLOCK_GRID;
    return samples;
}

static uint32_t trk_index(const track_t *t) { return (uint32_t)(t - trk); }

static uint32_t trk_midi_ch(uint32_t i) { return i; }   /* MIDI channel 0..15 of track i (keys -> MIDI out) */

static uint32_t scale_mask(const track_t *t)
{
    return SCALE_MASK[clamp(t->p[P_SCALE], 0, sizeof SCALE_MASK / sizeof SCALE_MASK[0] - 1)];
}

static uint32_t kb_map(const track_t *t, uint32_t k)
{
    static const int8_t DEGREE[12] = {0, -1, 1, -1, 2, 3, -1, 4, -1, 5, -1, 6};
    int32_t n = 53 + (int32_t)k;
#if FELUCCA_SLICE
    if (ENGINES[t->eng_req % NENGINES] == &ENG_SLICE)   /* SLICE: lowest key = slice 0 (C4 + ROOT), no scale */
        return (uint32_t)clamp(SLC_BASE + t->p[P_ROOT] + 12 * song.octave + (int32_t)k, 0, 127);
#endif
    if (t->p[P_QUANT] == 1) {                    /* SNAP: every key, rounded down to the scale (the old ON) */
        uint32_t mask = scale_mask(t), guard = 12;
        n += 12 * song.octave + t->p[P_TRANS];
        while (guard-- && !((mask >> (uint32_t)((n - t->p[P_ROOT] + 120) % 12)) & 1u))
            n--;
        return (uint32_t)clamp(n, 0, 127);
    }
    if (t->p[P_QUANT] == 2) {                    /* WHITE: white keys walk the scale, black keys are silent */
        uint32_t mask = scale_mask(t), i;
        int32_t count = 0, degree = DEGREE[n % 12], oct;
        if (degree < 0)
            return KB_SILENT;
        /* C4 is the root. Walk scale degrees on successive white keys, including
         * below C4; scales with 5, 6, 8 or 12 notes still have no duplicated degrees. */
        degree += (n / 12 - 5) * 7;
        for (i = 0; i < 12u; i++)
            count += (mask >> i) & 1u;
        oct = degree / count;
        degree %= count;
        if (degree < 0) {
            degree += count;
            oct--;
        }
        for (i = 0; i < 12u; i++)
            if ((mask >> i) & 1u) {
                if (!degree)
                    break;
                degree--;
            }
        n = 60 + t->p[P_ROOT] + 12 * oct + (int32_t)i;
    }
    return (uint32_t)clamp(n + 12 * song.octave + t->p[P_TRANS], 0, 127);
}

/* ------------------------------------------------------------- arp --- */
static void arp_add(track_t *t, uint32_t note)
{
    uint32_t i;
    if (t->p[P_AHOLD] && t->arp_phys == 0u)
        t->nheld = 0;                               /* new chord replaces the latched one */
    t->arp_phys++;                                  /* every key-down: arp_remove counts every key-up */
    for (i = 0; i < t->nheld; i++)
        if (t->held[i] == note)
            return;                                 /* repeated note-on: not a new note */
    if (t->nheld < 16u)
        t->held[t->nheld++] = (uint8_t)note;
    if (t->nheld == 1u) {
        t->arp_pos = 0xFFFFFFF;                     /* fire on this block */
        t->arp_idx = 0xFFFFFFFFu;
    }
}

static void arp_remove(track_t *t, uint32_t note)
{
    uint32_t i, k = 0;
    if (t->arp_phys)
        t->arp_phys--;
    if (t->p[P_AHOLD])
        return;
    for (i = 0; i < t->nheld; i++)
        if (t->held[i] != note)
            t->held[k++] = t->held[i];
    t->nheld = (uint8_t)k;
}

/* one ARP note: the next of the held notes */
static __attribute__((noinline)) void arp_fire(track_t *t, uint32_t period)
{
    uint32_t cnt, list[64], len = 0, i, j, o;
    /* build the note list: held notes (sorted or as played) over OCT octaves */
    for (i = 0; i < t->nheld; i++)
        list[i] = t->held[i];
    cnt = t->nheld;
    if (!t->p[P_AORDER])
        for (i = 1; i < cnt; i++)
            for (j = i; j > 0 && list[j - 1] > list[j]; j--) {
                uint32_t x = list[j];
                list[j] = list[j - 1];
                list[j - 1] = x;
            }
    for (o = 0; o < (uint32_t)t->p[P_AOCT]; o++)
        for (i = 0; i < cnt && len < 64u; i++)
            list[len++] = clamp((int32_t)list[i] + 12 * (int32_t)o, 0, 127);
    t->arp_idx++;
    switch (t->p[P_AMODE]) {
    case 2:
        j = len - 1u - t->arp_idx % len;
        break;
    case 3: {
        uint32_t cyc = len > 1u ? 2u * len - 2u : 1u, k = t->arp_idx % cyc;
        j = k < len ? k : cyc - k;
        break;
    }
    case 4:
        j = rng() % len;
        break;
    default:
        j = t->arp_idx % len;
        break;
    }
    if (t->arp_note)
        trk_note_off(t, t->arp_note);
    t->arp_note = 0;
    if ((uint32_t)(rng() & 127u) <= (uint32_t)t->p[P_APROB]) {
        t->arp_note = (uint8_t)list[j];
        t->arp_off = period * (uint32_t)t->p[P_AGATE] / 128u;
        trk_note_on(t, t->arp_note, 100);
    }
}

/* external clock: every ARP note due in this advance, the remainder kept (Felucca) */
static __attribute__((noinline)) void arp_external_due(track_t *t, uint32_t period, int32_t sw)
{
    uint32_t duration = period + (uint32_t)((t->arp_idx & 1u) ? sw : -sw);
    while (t->arp_pos >= duration) {
        t->arp_pos -= duration;
        arp_fire(t, period);
        duration = period + (uint32_t)((t->arp_idx & 1u) ? sw : -sw);
    }
    if (t->arp_note) {
        if (t->arp_off <= t->arp_pos) {
            trk_note_off(t, t->arp_note);
            t->arp_note = 0;
        } else {
            t->arp_off -= t->arp_pos;
        }
    }
}

/* n: the ARP's advance; gate_n: its notes' (with an external clock and the transport stopped, the ARP waits
 * for the master, its sounding note still ends) */
static void arp_tick(track_t *t, uint32_t n, uint32_t gate_n)
{
    uint32_t period;
    int32_t sw;
    if (t->arp_note) {
        if (t->arp_off <= gate_n) {
            trk_note_off(t, t->arp_note);
            t->arp_note = 0;
        } else {
            t->arp_off -= gate_n;
        }
    }
    if (!t->p[P_AMODE] || !t->nheld) {
        if (!t->nheld && t->arp_note) {
            trk_note_off(t, t->arp_note);
            t->arp_note = 0;
        }
        return;
    }
    period = div_samples((uint32_t)t->p[P_ARATE]);
    sw = t->p[P_ASWING] * (int32_t)period / 250;
    t->arp_pos += n;
    if (t->arp_pos < period + (uint32_t)((t->arp_idx & 1u) ? sw : -sw) && t->arp_pos != 0xFFFFFFF + n)
        return;
    if (song.g[G_CLOCK] && t->arp_pos != 0xFFFFFFFu + n) {
        arp_external_due(t, period, sw);
        return;
    }
    if (song.g[G_CLOCK])
        midi_arp_grid[trk_index(t)].remainder = 0;
    t->arp_pos = 0;
    arp_fire(t, period);
}

/* -------------------------------------------------------- note input --- */
/* the length of step idx in samples: SWING (the track's + the global) makes the even steps longer
 * and the odd ones shorter, so every odd step starts late */
static uint32_t step_samples(const track_t *t, uint32_t period, uint32_t idx)
{
    int32_t sw = (t->p[P_SSWING] + song.g[G_SWING]) * (int32_t)period / 250;
    return period + (uint32_t)((idx & 1u) ? -sw : sw);
}

/* live recording: the note goes into the nearest step, as swung (the one playing, or
 * the next one when it is past the middle of the playing one). Overdub: a step that
 * holds notes gets this one added (a chord of up to 4; when full, the last note is
 * replaced); MONO / LEGATO / UNISON parts keep one note per step, as step entry does.
 * Held on (synth parts): each further step the sequencer enters while the note is
 * held becomes a TIE (rec_hold), up to the pattern length; a release before the middle
 * of the last one puts that step back (rec_release), so a short note stays one step.
 * A note recorded into another step ends the hold before (the step model ties the
 * notes of one step only). */
static void rec_note(track_t *t, uint32_t note, uint32_t vel)
{
    uint32_t len = t->p[P_SLEN] > 0 ? (uint32_t)t->p[P_SLEN] : 1u, idx = t->seq_idx % len, k;
    uint32_t period = div_samples((uint32_t)t->p[P_SDIV]);
    uint32_t next = t->seq_pos > step_samples(t, period, t->seq_idx) / 2u;
    step_t *s;
    if (next)
        idx = (idx + 1u) % len;
    s = &t->step[idx];
    if (s->time != ST_NOTE || !s->n || t->p[P_VOICE] != V_POLY) {
        s->n = 0;                                   /* a fresh step */
        s->flags = 0;
        s->vel = 0;
    }
    for (k = 0; k < s->n && s->note[k] != note; k++)
        ;
    if (k == s->n) {
        if (s->n < 4u)
            s->n++;
        s->note[s->n - 1u] = (uint8_t)note;
    }
    s->time = ST_NOTE;
    if (vel > 110)
        s->flags |= SF_ACCENT;
    if (vel > s->vel)
        s->vel = (uint8_t)vel;
    t->seq_active = 1;
    if (next) {                                     /* it sounds now: the step must not trigger it again */
        if (t->rskip_idx != idx)
            t->rskip_n = 0;
        t->rskip_idx = (uint8_t)idx;
        if (t->rskip_n < 4u)
            t->rskip[t->rskip_n++] = (uint8_t)note;
    }
    if (!t->rh_n || t->rh_start != idx) {           /* a new hold (one in another step ends) */
        t->rh_n = 0;
        t->rh_start = (uint8_t)idx;
        t->rh_ties = 0;
    }
    for (k = 0; k < t->rh_n && t->rh_note[k] != note; k++)
        ;
    if (k == t->rh_n && t->rh_n < 4u)
        t->rh_note[t->rh_n++] = (uint8_t)note;      /* a chord: held until its last key is up */
}

/* the sequencer enters step idx (before playing it): a recorded note still held ties into it */
static void rec_hold(track_t *t, uint32_t idx, uint32_t len)
{
    step_t *s;
    uint32_t k;
    if (!t->rh_n)
        return;
    if (!((song.rec >> trk_index(t)) & 1u) || t->rh_ties + 1u >= len) {
        t->rh_n = 0;                                /* disarmed, or the whole pattern is this note */
        return;
    }
    if (idx == t->rh_start)
        return;                                     /* (recorded ahead into the step now starting) */
    s = &t->step[idx];
    t->rh_bak = *s;
    t->rh_last = (uint8_t)idx;
    t->rh_ties++;
    for (k = 0; k < 4u; k++)
        s->note[k] = 0;
    s->n = 0;
    s->time = ST_TIE;
    s->flags = 0;
    s->vel = 0;
}

/* a key of a recorded note is up: the hold ends with the last one */
static void rec_release(track_t *t, uint32_t note)
{
    uint32_t i, k = 0;
    for (i = 0; i < t->rh_n; i++)
        if (t->rh_note[i] != note)
            t->rh_note[k++] = t->rh_note[i];
    if (k == t->rh_n || (t->rh_n = (uint8_t)k))
        return;                                     /* not one of them, or others still held */
    if (t->rh_ties && t->seq_idx == t->rh_last &&
        t->seq_pos < step_samples(t, div_samples((uint32_t)t->p[P_SDIV]), t->seq_idx) / 2u)
        t->step[t->rh_last] = t->rh_bak;            /* released early in it: not held into this step */
}

static void input_on(track_t *t, uint32_t note, uint32_t vel)
{
    last_note = (uint8_t)note;
    sk_put(note, vel ? vel : 1u);                 /* the sketchbook hears everything */
    if (((song.rec >> trk_index(t)) & 1u) && song.playing)
        rec_note(t, note, vel);
    if (t->p[P_AMODE])
        arp_add(t, note);
    else
        trk_note_on(t, note, vel);
}

static void input_off(track_t *t, uint32_t note)
{
    sk_put(note, 0);
    rec_release(t, note);
    arp_remove(t, note);                            /* both: the note may have started in the */
    trk_note_off(t, note);                          /* other mode (ARP switched while held) */
}

static void keyboard_block(void)
{
    uint32_t cur = fm1_in.notes, ch, k;
    ch = cur ^ kb_prev;                           /* keys also sound while entering steps */
    if (!ch)
        return;
    for (k = 0; k < 27u; k++) {
        uint32_t mc;
        if (!((ch >> k) & 1u))
            continue;
        if ((cur >> k) & 1u) {                    /* the selected track; the key-up goes to the same one */
            kb_trk[k] = song.sel;
            kb_note[k] = (uint8_t)kb_map(&trk[kb_trk[k]], k);
            if (kb_note[k] == KB_SILENT)
                continue;
            input_on(&trk[kb_trk[k]], kb_note[k], 100);
            mc = trk_midi_ch(kb_trk[k]);
            midi_out_event(0x09u | (0x90u | mc) << 8 | (uint32_t)kb_note[k] << 16 | 100u << 24);
        } else {
            if (kb_note[k] == KB_SILENT)
                continue;
            input_off(&trk[kb_trk[k] % NTRK], kb_note[k]);
            mc = trk_midi_ch(kb_trk[k] % NTRK);
            midi_out_event(0x08u | (0x80u | mc) << 8 | (uint32_t)kb_note[k] << 16);
        }
    }
    kb_prev = cur;
}

/* -------------------------------------------------------- sequencer --- */
static void seq_start(void)
{
    uint32_t i;
    midi_grid_reset();
    for (i = 0; i < NTRK; i++) {                   /* every track from its step 0, together */
        track_t *t = &trk[i];
        t->seq_idx = (uint16_t)(t->p[P_SLEN] - 1);
        t->seq_pos = 0x7FFFFFFF;                   /* step 0 fires on the first block */
        t->rskip_n = 0;
        t->rh_n = 0;
    }
    song.tick = 0;
    song_beat_acc = 0;
    song_beat_on = 1;
    song.playing = 1;
    slicer_start();                                /* slicer.c: its step 0 with the sequencer's */
}

static void seq_release(track_t *t)
{
    uint32_t i;
    for (i = 0; i < t->seq_n; i++)
        trk_note_off(t, t->seq_notes[i]);
    t->seq_n = 0;
    t->seq_hold = 0;
    t->slide_glide = 0;                             /* live MONO / LEG keys must not glide after it */
}

/* 0.5.7: the steps every track would be on after `clocks` MIDI clocks from the master's Start (called on a beat,
 * where every division's steps meet: 1/4 24 clocks, 1/8 12, 1/16 6, 1/32 3, 8T 8, 16T 4) */
static void seq_place(uint32_t clocks)
{
    uint32_t i;
    for (i = 0; i < NTRK; i++) {
        track_t *t = &trk[i];
        uint32_t len = t->p[P_SLEN] ? (uint32_t)t->p[P_SLEN] : 1u;
        uint32_t cps = 24u / DIV_DEN[(uint32_t)t->p[P_SDIV] % 6u];
        uint32_t k = (clocks / cps) % len;
        t->seq_idx = (uint16_t)((k + len - 1u) % len);   /* (seq_tick: the next step is k) */
    }
}

static void seq_stop(void)
{
    uint32_t i;
    song.playing = 0;
    if (song.g[G_CLOCK])                           /* external clock: the arp stops with the transport, */
        for (i = 0; i < NPART; i++)                /* its sounding note too (HOLD keeps the latched chord) */
            if (trk[i].arp_note) {
                trk_note_off(&trk[i], trk[i].arp_note);
                trk[i].arp_note = 0;
            }
    for (i = 0; i < NTRK; i++) {
        seq_release(&trk[i]);
        trk[i].rh_n = 0;                           /* a recorded note held over the stop: as far as it got */
    }
}

/* play one step: TIE extends, REST releases, NOTE (re)triggers; a SLIDE on
 * the previous step makes this one legato with a glide (acid style). skip: bit k =
 * note k already sounds from live recording (not triggered, not released here). */
static void seq_step(track_t *t, const step_t *s, uint32_t period, uint32_t skip)
{
    uint32_t i, j, gate = period * (uint32_t)t->p[P_SGATE] / 128u;
    uint32_t vel = (s->flags & SF_ACCENT) ? 127u : (s->vel ? s->vel : 96u);
    uint32_t slide_in = t->seq_hold && t->seq_n;
    uint32_t len = t->p[P_SLEN] ? (uint32_t)t->p[P_SLEN] : 1u;
    uint32_t next_tie = t->step[(t->seq_idx + 1u) % len].time == ST_TIE;
    if (s->time == ST_TIE) {
        if (t->seq_n) {
            t->seq_off = gate + period / 2u;
            t->seq_hold = (s->flags & SF_SLIDE) != 0 || next_tie;   /* chains hold at any GATE / swing */
        }
        return;
    }
    if (s->time == ST_REST || !s->n) {
        seq_release(t);
        return;
    }
    t->slide_glide = (uint8_t)slide_in;
    if (!slide_in)
        seq_release(t);
    for (i = 0; i < s->n; i++)
        if (!((skip >> i) & 1u))
            trk_note_on(t, s->note[i], vel);
    if (slide_in)                                   /* release what is not held over */
        for (i = 0; i < t->seq_n; i++) {
            for (j = 0; j < s->n && s->note[j] != t->seq_notes[i]; j++)
                ;
            if (j == s->n)
                trk_note_off(t, t->seq_notes[i]);
        }
    t->seq_n = 0;
    for (i = 0; i < s->n; i++)
        if (!((skip >> i) & 1u))
            t->seq_notes[t->seq_n++] = s->note[i];
    t->seq_off = gate;
    t->seq_hold = (s->flags & SF_SLIDE) != 0 || next_tie;   /* next step a TIE: keep the notes to it */
}

static void seq_tick(track_t *t, uint32_t n)
{
    uint32_t period = div_samples((uint32_t)t->p[P_SDIV]), len = (uint32_t)t->p[P_SLEN];
    if (song.g[G_CLOCK])                           /* external clock: n is in MIDI_CLOCK_GRID units */
        n = midi_grid_advance(&midi_seq_grid[trk_index(t)], n, (uint32_t)t->p[P_SDIV]);
    if (t->seq_n && !t->seq_hold) {
        if (t->seq_off <= n)
            seq_release(t);
        else
            t->seq_off -= n;
    }
    if (!song.playing)
        return;
    t->seq_pos += n;
    for (;;) {
        uint32_t cur_len = step_samples(t, period, t->seq_idx);
        if (t->seq_pos < cur_len && t->seq_pos != 0x7FFFFFFFu + n)
            break;
        t->seq_pos = t->seq_pos >= 0x7FFFFFFFu ? 0 : t->seq_pos - cur_len;
        t->seq_idx = (uint16_t)((t->seq_idx + 1u) % (len ? len : 1u));
        rec_hold(t, t->seq_idx, len ? len : 1u);
        {
            const step_t *s = &t->step[t->seq_idx];
            uint32_t skip = 0, i, k;
            if (t->rskip_n && t->rskip_idx == t->seq_idx) {
                for (i = 0; i < s->n; i++)
                    for (k = 0; k < t->rskip_n; k++)
                        if (s->note[i] == t->rskip[k])
                            skip |= 1u << i;
                t->rskip_n = 0;
            }
            seq_step(t, s, period, skip);
        }
    }
}

/* MIDI in: the track a channel plays (0..15) */
static track_t *midi_track(uint32_t ch)
{
    return ch >= 1u && ch < NPART ? &trk[ch] : TSEL;      /* Modular One: channel 1 follows the selection */
}

/* a channel that plays the selected track: its note-off goes to the track its note-on went to,
 * even when another track was selected in between (else that note would hang) */
static uint8_t midi_sel_on[16][128];                  /* per channel and note: track + 1, 0 = none */
static track_t *midi_route(uint32_t ch, uint32_t note, int on)
{
    track_t *t = midi_track(ch);
    if (ch >= 1u && ch < NPART)
        return t;                                     /* a part's own channel (2, 3) */
    if (on)
        midi_sel_on[ch & 15u][note & 127u] = (uint8_t)(song.sel + 1u);
    else if (midi_sel_on[ch & 15u][note & 127u]) {
        t = &trk[(midi_sel_on[ch & 15u][note & 127u] - 1u) % NTRK];
        midi_sel_on[ch & 15u][note & 127u] = 0;
    }
    return t;
}

/* PLAYER (Modular One 0.2), on the selected part: OCT- + OCT+ held starts / stops it (ui_input.c);
 * while it plays, OCT+ = next piece, OCT- = back to the start, OCT- twice = the previous piece,
 * KNOB 1 = choose a piece in the list (the cassette screen, ui_draw.c).
 * The pieces: the songs loaded from the computer (m1_book.c, flash), then the sketches kept on
 * the device. They play on the part's own sound (POLY for the time of the playback), one after
 * the other, and from the first one again after the last. (The host tests add the Gymnopedie of
 * album_data.h: M1_GYMNO.)
 * Piece format (tools/gen_gymno_album.py, tools/fm1_songs.py): per note dt (from the previous
 * start, 10 ms), note, vel, len (20 ms); dt / len: 1 byte < 128, else 2 (high bit first). */
#define DEMO_HELD 32u
#define PL_MAX 48u
#define PL_NAME 16u
#define PL_MAXLEN (10u * 44100u)                 /* no note longer than 10 s */
#define PL_GAP (44100u * 3u / 2u)                /* 1.5 s of silence between two pieces */
typedef struct {
    const uint8_t *data;
    uint32_t n, dur10;                   /* notes, length (10 ms) */
    char name[PL_NAME];
} pl_item_t;
#ifdef M1_GYMNO
#include "album_data.h"
static pl_item_t pl_item[PL_MAX] = {{AL_DATA, AL_N, 0, "SATIE GYMNOPEDIE"}};
static uint32_t pl_count = 1;
#else
static pl_item_t pl_item[PL_MAX];
static uint32_t pl_count;                /* written by m1_book.c only while nothing plays */
#endif
static volatile uint8_t demo_req;        /* 1 play, 2 stop, 3 next, 4 restart, 5 previous, 6 pl_target (from the UI) */
static volatile uint8_t pl_target;       /* the piece chosen in the list */
static uint8_t pl_cursor;                /* the list's cursor (UI) */
static uint32_t pl_pick_ms;              /* KNOB 1 last turned (UI): the choice plays 0.8 s later */
static uint32_t pl_list_ms;
static uint8_t seq_list;                 /* SEQ held: the tape's list is up (ui_input.c), playing or not */
static uint8_t pl_songs;                 /* the songs come first in the list, the sketches after (m1_book.c) */
static uint8_t pl_start;                 /* where the player starts (0; after an erase, where it was) */
static uint8_t pl_del;                   /* UI: erase asked for piece pl_del - 1, REC held again confirms */
static uint32_t pl_del_ms;              /* KNOB 1 last turned (UI): the list stays up 5 s */
static volatile uint8_t demo_on;         /* playing (read by the UI) */
static volatile uint8_t pl_idx;          /* the piece playing (read by the UI) */
static volatile uint32_t pl_shown;       /* +1 at each piece start: the UI shows its name */
static const uint8_t *pl_data;
static uint32_t pl_n, pl_wait;
static uint32_t demo_pos, demo_i, demo_rd, demo_at;
static uint32_t nx_at, nx_note, nx_len, nx_vel;
static int nx_ok;
static uint8_t demo_t;
static int16_t demo_voice;
static struct { uint32_t off; uint8_t note; } demo_held[DEMO_HELD];

static void demo_release(void)
{
    track_t *t = &trk[demo_t];
    uint32_t k;
    for (k = 0; k < DEMO_HELD; k++)
        if (demo_held[k].note) {
            trk_note_off(t, demo_held[k].note);
            demo_held[k].note = 0;
        }
}

static void demo_end(void)
{
    demo_release();
    trk[demo_t].p[P_VOICE] = demo_voice;
    demo_on = 0;
}

static uint32_t al_var(void)
{
    uint32_t v = pl_data[demo_rd++];
    if (v & 0x80u)
        v = ((v & 0x7Fu) << 8) | pl_data[demo_rd++];
    return v;
}

/* the next note of the piece: 0 at the end; at, len in samples */
static int demo_next(uint32_t *at, uint32_t *note, uint32_t *len, uint32_t *vel)
{
    if (demo_i >= pl_n)
        return 0;
    demo_i++;
    demo_at += al_var() * 441u;                  /* 10 ms */
    *at = demo_at;
    *note = pl_data[demo_rd++] & 0x7Fu;
    *vel = pl_data[demo_rd++] & 0x7Fu;
    if (!*vel)
        *vel = 1;
    *len = al_var() * 882u;                      /* 20 ms */
    if (*len > PL_MAXLEN)
        *len = PL_MAXLEN;
    return 1;
}

static void demo_hold(uint32_t note, uint32_t off)
{
    uint32_t k, f = DEMO_HELD, old = DEMO_HELD;
    for (k = 0; k < DEMO_HELD; k++) {
        if (demo_held[k].note == note) {         /* the same key again: one note, the longer end */
            if (off > demo_held[k].off)
                demo_held[k].off = off;
            return;
        }
        if (!demo_held[k].note && f == DEMO_HELD)
            f = k;
        if (demo_held[k].note && (old == DEMO_HELD || demo_held[k].off < demo_held[old].off))
            old = k;
    }
    if (f == DEMO_HELD) {                        /* full: the one ending first lets go now */
        trk_note_off(&trk[demo_t], demo_held[old].note);
        f = old;
    }
    demo_held[f].note = (uint8_t)note;
    demo_held[f].off = off;
}

/* the length of a piece (10 ms): the end of its last note */
static uint32_t pl_measure(const uint8_t *d, uint32_t n)
{
    uint32_t i, rd = 0, t = 0, end = 0;
    for (i = 0; i < n; i++) {
        uint32_t v = d[rd++], len;
        if (v & 0x80u)
            v = ((v & 0x7Fu) << 8) | d[rd++];
        t += v;
        rd += 2u;
        len = d[rd++];
        if (len & 0x80u)
            len = ((len & 0x7Fu) << 8) | d[rd++];
        if (len * 2u > PL_MAXLEN / 441u)
            len = PL_MAXLEN / 882u;
        if (t + len * 2u > end)
            end = t + len * 2u;
    }
    return end;
}

/* start piece idx (past the last one: the first again, the playlist loops) */
static void pl_open(uint32_t idx)
{
    demo_release();
    pl_wait = 0;
    if (!pl_count) {
        demo_end();
        return;
    }
    if (idx >= pl_count)
        idx = 0;
    pl_idx = (uint8_t)idx;
    pl_data = pl_item[idx].data;
    pl_n = pl_item[idx].n;
    demo_pos = demo_i = demo_rd = demo_at = 0;
    nx_ok = demo_next(&nx_at, &nx_note, &nx_len, &nx_vel);
    pl_shown++;
}

static void demo_block(uint32_t n)
{
    track_t *t;
    uint32_t k, r = demo_req;
    demo_req = 0;
    if (r == 1u && !demo_on) {
        demo_t = song.sel;
        t = &trk[demo_t];
        trk_all_off(t);
        demo_voice = t->p[P_VOICE];
        t->p[P_VOICE] = V_POLY;                  /* chords: POLY while it plays, the part's mode after */
        demo_on = 1;
        pl_open(pl_start);
        pl_start = 0;
    } else if (demo_on) {
        if (r == 1u || r == 2u)
            demo_end();
        else if (r == 3u)
            pl_open(pl_idx + 1u);
        else if (r == 4u)
            pl_open(pl_idx);
        else if (r == 5u)
            pl_open(pl_idx ? pl_idx - 1u : pl_count - 1u);
        else if (r == 6u)
            pl_open(pl_target);
    }
    if (!demo_on)
        return;
    t = &trk[demo_t];
    if (pl_wait) {                               /* the silence between two pieces */
        if (pl_wait > n)
            pl_wait -= n;
        else
            pl_open(pl_idx + 1u);
        return;
    }
    for (k = 0; k < DEMO_HELD; k++)              /* the notes whose time is up */
        if (demo_held[k].note && demo_pos >= demo_held[k].off) {
            trk_note_off(t, demo_held[k].note);
            demo_held[k].note = 0;
        }
    while (nx_ok && nx_at <= demo_pos) {         /* the notes starting in this block */
        trk_note_on(t, nx_note, nx_vel);
        demo_hold(nx_note, nx_at + nx_len);
        nx_ok = demo_next(&nx_at, &nx_note, &nx_len, &nx_vel);
    }
    demo_pos += n;
    if (!nx_ok) {                                /* the piece is over once its last note ends */
        for (k = 0; k < DEMO_HELD && !demo_held[k].note; k++)
            ;
        if (k == DEMO_HELD)
            pl_wait = PL_GAP;
    }
}

/* SKETCHBOOK (Modular One 0.2): every note played (keys and MIDI in) goes into a ring, in RAM only.
 * REC held keeps the last phrase as a sketch (m1_book.c writes it to flash): a phrase starts at
 * the first note after at least SK_GAP of silence (no key held). Keeping again right away, with
 * nothing played in between, reaches one phrase further back each time. */
#define SK_EV 1536u
#define SK_GAP (4u * 44100u)                     /* 4 s of silence between two phrases */
#define SK_WINDOW (120u * 44100u)                /* only the last 2 minutes */
#define SK_STARTS 64u
typedef struct {
    uint32_t t;                                  /* sk_clock at the event */
    uint8_t note, vel;                           /* vel 0 = note off */
    uint8_t rsv[2];
} sk_ev_t;
static sk_ev_t sk_ev[SK_EV];
static volatile uint32_t sk_w;                   /* events written (the ring holds the last SK_EV) */
static volatile uint32_t sk_clock;               /* samples, since boot (wraps after 27 h: differences only) */
static volatile uint8_t m1_del_req;              /* list item + 1 to erase (ui_input.c, a sketch): m1_book.c */
static volatile uint8_t m1_keep_req;             /* REC held (ui_input.c): m1_book.c keeps a sketch */

static void sk_put(uint32_t note, uint32_t vel)
{
    sk_ev_t *e = &sk_ev[sk_w % SK_EV];
    e->t = sk_clock;
    e->note = (uint8_t)(note & 0x7Fu);
    e->vel = (uint8_t)(vel & 0x7Fu);
    sk_w++;
}

static uint32_t sk_put_var(uint8_t *o, uint32_t n, uint32_t max, uint32_t v)
{
    if (v > 0x7FFFu)
        v = 0x7FFFu;
    if (v < 128u) {
        if (n < max)
            o[n] = (uint8_t)v;
        return n + 1u;
    }
    if (n + 1u < max) {
        o[n] = (uint8_t)(0x80u | v >> 8);
        o[n + 1u] = (uint8_t)v;
    }
    return n + 2u;
}

/* The phrases of the ring, oldest first: starts[] gets the index (in sk_w counting) of the note
 * on that opens each one. Returns their count (the last SK_STARTS at most). */
static uint32_t sk_phrases(uint32_t w, uint32_t now, uint32_t *starts)
{
    static uint8_t held[128];
    uint32_t i, first = w > SK_EV ? w - SK_EV : 0u, ns = 0, nheld = 0, quiet = 0, any = 0;
    for (i = 0; i < 128u; i++)
        held[i] = 0;
    for (i = first; i < w; i++) {
        const sk_ev_t *e = &sk_ev[i % SK_EV];
        if (now - e->t > SK_WINDOW)              /* older than the window: only the keys it holds count */
            first = i + 1u;
        if (e->vel) {
            if (i >= first && !nheld && (!any || e->t - quiet >= SK_GAP)) {
                if (ns == SK_STARTS) {
                    uint32_t k;
                    for (k = 1; k < SK_STARTS; k++)
                        starts[k - 1u] = starts[k];
                    ns--;
                }
                starts[ns++] = i;
            }
            if (i >= first)
                any = 1;
            if (!held[e->note]) {
                held[e->note] = 1;
                nheld++;
            }
        } else if (held[e->note]) {
            held[e->note] = 0;
            if (!--nheld)
                quiet = e->t;
        }
    }
    return ns;
}

/* Pack the phrases [depth back .. now] into out (the piece format above). Returns the bytes
 * (0: nothing played); *notes, *dur10 (10 ms) and *got (phrases taken, <= depth) describe it. */
static uint32_t sk_extract(uint32_t depth, uint8_t *out, uint32_t max, uint32_t *notes, uint32_t *dur10, uint32_t *got)
{
    static uint32_t starts[SK_STARTS];
    uint32_t w = sk_w, now = sk_clock, ns = sk_phrases(w, now, starts), i, j, n = 0, cnt = 0, t0, prev, end = 0;
    *notes = *dur10 = *got = 0;
    if (!ns || !depth)
        return 0;
    if (depth > ns)
        depth = ns;
    *got = depth;
    i = starts[ns - depth];
    t0 = prev = sk_ev[i % SK_EV].t;
    for (; i < w; i++) {
        const sk_ev_t *e = &sk_ev[i % SK_EV];
        uint32_t off = now, len, m;
        if (!e->vel)
            continue;
        for (j = i + 1u; j < w; j++) {           /* its end: the next off, or the same key again */
            const sk_ev_t *f = &sk_ev[j % SK_EV];
            if (f->note == e->note) {
                off = f->t;
                break;
            }
        }
        len = (off - e->t + 441u) / 882u;
        if (!len)
            len = 1;
        m = n;
        n = sk_put_var(out, n, max, (e->t - prev + 220u) / 441u);
        if (n + 1u < max) {
            out[n] = e->note;
            out[n + 1u] = e->vel;
        }
        n = sk_put_var(out, n + 2u, max, len);
        if (n > max) {                           /* full: the sketch ends before this note */
            n = m;
            break;
        }
        prev = e->t;
        cnt++;
        if (off - t0 > end)
            end = off - t0;
    }
    *notes = cnt;
    *dur10 = end / 441u;
    return cnt ? n : 0u;
}

/* everything that happens between two rendered blocks */
#include "midi_clock.c"                            /* external MIDI clock (Felucca): USB or TRS */

static void events_block(uint32_t n)
{
    uint32_t i, pr, seq_n = n;
    uint32_t clock_mode = (uint32_t)song.g[G_CLOCK];
    sk_clock += n;
    if (midi_clock.mode != clock_mode) {               /* CLK changed: stop, forget the old clock */
        seq_stop();
        memset(&midi_clock, 0, sizeof midi_clock);
        midi_clock.mode = (uint8_t)clock_mode;
        midi_beat_samples = 0;
    }
    if (transport_req == 1u) {
        if (clock_mode && midi_clock.join)
            midi_clock.join = 0;                       /* PLAY again while waiting: never mind */
        else if (clock_mode && midi_clock.mpos_ok && midi_clock.mrun && fm1_ms - midi_clock.mlast_ms < 500u)
            midi_clock.join = 1;                       /* 0.5.7: the master is playing: join it in place, next beat */
        else if (clock_mode)
            midi_clock_transport(0xFAu, fm1_ms);       /* PLAY with CLK USB / TRS: waits for the master's clock */
        else
            seq_start();
        transport_req = 0;
    } else if (transport_req == 2u) {
        seq_stop();
        transport_req = 0;
    }
    pr = panic_req;
    panic_req = 0;
    for (i = 0; i < NTRK; i++) {
        track_t *t = &trk[i];
        if ((pr >> i) & 1u) {
            trk_all_off(t);
            t->nheld = 0;
            t->arp_phys = 0;
            t->arp_note = 0;
        }
        if (i < NPART)
            engine_block(t);                          /* engine switch: fade, then switch (voice.c) */
        /* ARP turned off, or HOLD released with no key down: drop the latched chord */
        if ((t->armp && !t->p[P_AMODE]) || (t->aholdp && !t->p[P_AHOLD] && !t->arp_phys)) {
            t->nheld = 0;
            if (!t->p[P_AMODE])
                t->arp_phys = 0;
            if (t->arp_note) {
                trk_note_off(t, t->arp_note);
                t->arp_note = 0;
            }
        }
        t->armp = t->p[P_AMODE];
        t->aholdp = t->p[P_AHOLD];
    }
    keyboard_block();
    demo_block(n);
    while (mi_r != mi_w) {                            /* USB-MIDI (and TRS) in */
        uint32_t at = mi_r % MQ, pkt = midi_in_q[at], status = (pkt >> 8) & 0xFFu;
        uint32_t st = status & 0xF0u, ch = status & 0x0Fu;
        uint32_t d1 = (pkt >> 16) & 0x7Fu, d2 = (pkt >> 24) & 0x7Fu;
        uint32_t source = midi_in_source[at] ? midi_in_source[at] : 1u, ms = midi_in_ms[at];
        mi_r++;
        if (status >= 0xF8u) {                        /* Clock, Start, Continue, Stop: from the CLK source only */
            if (clock_mode == source) {
                if (status == 0xF8u) {
                    /* 0.5.7: PLAY while the master runs (or its Continue from a Song Position) waits for the master's
                     * next beat, then every track starts on the step it would be on had it played since the
                     * master's Start: in place, whatever the metre, the lengths and the divisions */
                    if (midi_clock.join && midi_clock.mrun && midi_clock.mpos % 24u == 0u) {
                        midi_clock.join = 0;
                        midi_clock_transport(0xFAu, ms);
                        seq_place(midi_clock.mpos);
                    }
                    if (midi_clock.mrun)
                        midi_clock.mpos++;
                    midi_clock.mlast_ms = ms;
                    midi_clock_pulse(ms);
                } else {
                    midi_clock.join = 0;
                    if (status == 0xFAu) {                 /* the master's Start: its bar 1 */
                        midi_clock.mpos = 0;
                        midi_clock.mpos_ok = midi_clock.mrun = 1;
                        midi_clock.spp_new = 0;
                        midi_clock_transport(status, ms);
                    } else if (status == 0xFBu && midi_clock.spp_new) {
                        /* 0.5.7: Continue from a Song Position (the master started mid-song): its place is known */
                        midi_clock.mpos = midi_clock.spp * 6u;
                        midi_clock.mpos_ok = midi_clock.mrun = 1;
                        midi_clock.spp_new = 0;
                        if (midi_clock.mpos % 24u == 0u) {
                            midi_clock_transport(0xFAu, ms);
                            seq_place(midi_clock.mpos);
                        } else {
                            seq_stop();
                            midi_clock.join = 1;           /* (from its next beat) */
                        }
                    } else if (status == 0xFBu) {
                        midi_clock.mrun = 1;
                        midi_clock_transport(status, ms);
                    } else {
                        midi_clock.mrun = 0;
                        midi_clock_transport(status, ms);
                    }
                }
            }
        } else if (status == 0xF2u) {                 /* 0.5.7: Song Position Pointer, from the CLK source */
            if (clock_mode == source) {
                midi_clock.spp = d1 | d2 << 7;
                midi_clock.spp_new = 1;
            }
        } else if (st == 0x90u && d2)
            input_on(midi_route(ch, d1, 1), d1, d2);
        else if (st == 0x80u || st == 0x90u)
            input_off(midi_route(ch, d1, 0), d1);
    }
    if (clock_mode) {
        seq_n = 0;
        if (song.playing) {
            uint32_t last = midi_clock.have_pulse ? midi_clock.last_ms : midi_clock.start_ms;
            if (fm1_ms - last > 500u) {
                seq_stop();                           /* cable loss must not leave a running held note */
                midi_clock.tempo_valid = 0;
                clock_lost = (uint8_t)clock_mode;
            } else
                seq_n = midi_clock_advance(fm1_ms);
        }
    }
    for (i = 0; i < NTRK; i++)
        seq_tick(&trk[i], seq_n);
    for (i = 0; i < NPART; i++) {
        uint32_t arp_n = clock_mode ? midi_grid_advance(&midi_arp_grid[i], seq_n, (uint32_t)trk[i].p[P_ARATE]) : n;
        arp_tick(&trk[i], arp_n, clock_mode && song.playing ? arp_n : n);
    }
    if (song.playing) {
        song.tick++;
        /* 0.5.3: the PLAY LED beats with the tempo (lit the first quarter of each beat): the master's clock
         * when CLK follows one, else the song's BPM */
        if (clock_mode) {
            song_beat_on = (uint8_t)(midi_clock.pos % MIDI_CLOCK_GRID < MIDI_CLOCK_GRID / 4u);
        } else {
            uint32_t b = beat_samples();
            song_beat_acc += n;
            while (song_beat_acc >= b)
                song_beat_acc -= b;
            song_beat_on = (uint8_t)(song_beat_acc < b / 4u);
        }
    }
}
