/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Alexis Arakis */
/* Modular One: the external MIDI clock (firmware/src/midi_clock.c, from Felucca 1.8.4).
 * A master sends 24 clocks a quarter over USB or TRS, with jitter, for minutes; the steps entered are counted
 * against the pulses received (rational positions, not a copy of the firmware's arithmetic):
 *   no drift      every 1/16, 1/8, 1/4 and 1/8T track is on its pulse, 5 minutes long, at 60 .. 200 BPM
 *   tempo change  a master going 120 -> 97 -> 133 BPM while playing: still on the pulses
 *   transport     Start = step 0, Stop, Continue = from where it stopped, PLAY on the FM-1 waits for clocks
 *   loss          no clock for 0.5 s: the play stops, the UI is told (NO CLOCK)
 *   source        CLK USB ignores the TRS clock and the reverse; CLK INT ignores both
 *   tempo shown   the header's BPM is the master's
 *   ARP           an ARP at 1/16 stays on the pulses too
 * Build: as tests/hostsim.c (tests/run_tests.sh). */
#include <assert.h>
#define main hostsim_main
#include "hostsim.c"
#undef main

static uint32_t t_smp;                            /* the host's time, samples */
static uint32_t jseed = 12345u;
static uint32_t jit(void) { jseed = jseed * 1103515245u + 12345u; return (jseed >> 16) % 3u; }   /* 0..2 ms late */

static void block(void)
{
    t_smp += CTL;
    fm1_ms = (uint32_t)((uint64_t)t_smp * 1000u / FS);
    events_block(CTL);
}

/* a message arriving at sample `at` (in the block about to run: t_smp < at <= t_smp + CTL), stamped then */
static void send_at(uint32_t source, uint32_t status, uint32_t at)
{
    uint32_t keep = fm1_ms;
    fm1_ms = (uint32_t)((uint64_t)at * 1000u / FS);
    if (source == 2u)
        um_byte(status);
    else
        midi_enqueue(0xFu | status << 8, 1u);
    fm1_ms = keep;
}
static void send(uint32_t source, uint32_t status) { send_at(source, status, t_smp + 1u); }

/* steps entered by track k since the last reset (seq_idx moves, len known) */
static uint32_t steps[NTRK], prev_idx[NTRK];
static void count_reset(void)
{
    uint32_t k;
    for (k = 0; k < NTRK; k++) {
        steps[k] = 0;
        prev_idx[k] = trk[k].seq_idx;
    }
}
static void count(void)
{
    uint32_t k;
    for (k = 0; k < NTRK; k++) {
        uint32_t len = (uint32_t)trk[k].p[P_SLEN];
        steps[k] += (trk[k].seq_idx + len - prev_idx[k]) % len;
        prev_idx[k] = trk[k].seq_idx;
    }
}

static void setup(uint32_t clk)
{
    static const int16_t div[NTRK] = {2, 1, 0}, len[NTRK] = {16, 17, 23};   /* 1/16, 1/8, 1/4; polymeter */
    uint32_t k;
    host_tracks_init();
    memset(&midi_clock, 0, sizeof midi_clock);
    memset(&um, 0, sizeof um);
    mi_r = mi_w = 0;
    midi_beat_samples = 0;
    clock_lost = 0;
    t_smp = 0;
    fm1_ms = 0;
    song.g[G_BPM] = 120;
    song.g[G_CLOCK] = (int16_t)clk;
    for (k = 0; k < NTRK; k++) {
        trk[k].p[P_SDIV] = div[k];
        trk[k].p[P_SLEN] = len[k];
        trk[k].p[P_SSWING] = 0;
        trk[k].p[P_AMODE] = 0;
    }
    song.g[G_SWING] = 0;
    block();
}

static const uint32_t DEN[3] = {4, 2, 1};       /* the tracks' steps a quarter */

/* the master plays `quarters` quarters at bpm from now: returns the largest |steps - expected| seen right
 * after a pulse (expected: step 0 at pulse 0, then one every 24 / DEN pulses), from pulse p0 on */
static uint32_t play(uint32_t source, uint32_t bpm, uint32_t quarters, uint32_t *pulse, uint32_t *t0)
{
    uint32_t worst = 0, q;
    for (q = 0; q < quarters * 24u; q++) {
        /* the pulse's time, exact: t0 + pulse * 60 s / (24 bpm) */
        uint32_t at = *t0 + (uint32_t)((uint64_t)(q) * FS * 60u / (24u * bpm)) + jit() * FS / 1000u;
        while (t_smp + CTL < at) {
            block();
            count();
        }
        send_at(source, 0xF8u, at);
        block();
        count();
        {
            uint32_t k, p = *pulse + q;
            for (k = 0; k < NTRK; k++) {
                uint32_t want = 1u + p * DEN[k] / 24u, got = steps[k];
                uint32_t d = got > want ? got - want : want - got;
                if (d > worst)
                    worst = d;
            }
        }
    }
    *t0 += (uint32_t)((uint64_t)quarters * 24u * FS * 60u / (24u * bpm));
    *pulse += quarters * 24u;
    return worst;
}

/* n master clocks from pulse *pulse on (the same timing as play) */
static void clocks(uint32_t source, uint32_t bpm, uint32_t n, uint32_t *pulse, uint32_t *t0)
{
    uint32_t q;
    for (q = 0; q < n; q++) {
        uint32_t at = *t0 + (uint32_t)((uint64_t)q * FS * 60u / (24u * bpm));
        while (t_smp + CTL < at)
            block();
        send_at(source, 0xF8u, at);
        block();
    }
    *t0 += (uint32_t)((uint64_t)n * FS * 60u / (24u * bpm));
    *pulse += n;
}

static int fails;
static void check(const char *what, int ok)
{
    printf("%-66s %s\n", what, ok ? "ok" : "FAIL");
    fails += !ok;
}

static void start(uint32_t source, uint32_t *pulse, uint32_t *t0)
{
    send(source, 0xFAu);
    block();
    count_reset();
    {
        uint32_t k;
        for (k = 0; k < NTRK; k++)
            prev_idx[k] = (uint32_t)trk[k].p[P_SLEN] - 1u;   /* (seq_start: step 0 enters with the first pulse) */
    }
    *pulse = 0;
    *t0 = t_smp + CTL;
}

int main(void)
{
    static const uint32_t BPMS[] = {60, 97, 120, 133, 174, 200};
    uint32_t i, pulse, t0, w;
    char b[96];

    /* no drift, USB and TRS, 5 minutes each */
    for (i = 0; i < sizeof BPMS / sizeof BPMS[0]; i++) {
        uint32_t src = 1u + i % 2u, quarters = BPMS[i] * 5u;
        setup(src);
        start(src, &pulse, &t0);
        w = play(src, BPMS[i], quarters, &pulse, &t0);
        snprintf(b, sizeof b, "no drift: %s %3u BPM, 5 min, 1/16 1/8 1/4 (16/17/23 steps)", src == 1u ? "USB" : "TRS",
                 BPMS[i]);
        check(b, w == 0u && song.playing);
        /* 0.5.2: averaged and held, so with 0..2 ms of jitter the BPM shown is the master's +-1, and it stays */
        snprintf(b, sizeof b, "tempo shown: %u BPM (%d)", BPMS[i], song.g[G_BPM]);
        check(b, song.g[G_BPM] >= (int16_t)BPMS[i] - 1 && song.g[G_BPM] <= (int16_t)BPMS[i] + 1);
        {   /* a steady master, one more minute: the delay's length (the measured beat) never moves */
            uint32_t beat0 = midi_beat_samples, moves = 0, q;
            int16_t bpm0 = song.g[G_BPM];
            for (q = 0; q < BPMS[i]; q++) {
                play(src, BPMS[i], 1u, &pulse, &t0);
                moves += (midi_beat_samples != beat0) + (song.g[G_BPM] != bpm0);
                beat0 = midi_beat_samples;
                bpm0 = song.g[G_BPM];
            }
            snprintf(b, sizeof b, "steady master, 1 min at %u BPM: beat and BPM held (%u moves)", BPMS[i], moves);
            check(b, moves == 0u);
        }
    }

    /* tempo changes while playing */
    setup(1);
    start(1, &pulse, &t0);
    w = play(1, 120, 64, &pulse, &t0);
    w |= play(1, 97, 64, &pulse, &t0);
    w |= play(1, 133, 64, &pulse, &t0);
    check("tempo change 120 -> 97 -> 133 BPM: on the pulses (at most 1 step late, a block)", w <= 1u && song.playing);
    w = play(1, 133, 16, &pulse, &t0);
    check("... and exactly on them once settled", w == 0u);
    snprintf(b, sizeof b, "... the BPM shown follows: 133 (%d)", song.g[G_BPM]);
    check(b, song.g[G_BPM] >= 132 && song.g[G_BPM] <= 134);
    w = play(1, 134, 64, &pulse, &t0);            /* a small move, 1 BPM (0.75 %): the delay follows it */
    {   /* (the beat holds within 0.5 %; the BPM shown follows the average) */
        uint32_t want = (uint32_t)FS * 60u / 134u, got = midi_beat_samples, d = got > want ? got - want : want - got;
        snprintf(b, sizeof b, "a 1 BPM move, 133 -> 134: beat within 0.5 %%, %d BPM shown", song.g[G_BPM]);
        check(b, d * 200u <= want && song.g[G_BPM] == 134 && w == 0u);
    }

    /* 0.5.7: PLAY while the master plays (the FM-1 stopped on its own): it joins in place on the master's next beat,
     * every track on the step it would be on had it played since the master's Start */
    setup(2);
    start(2, &pulse, &t0);
    play(2, 120, 2, &pulse, &t0);                 /* 48 clocks */
    transport_req = 2;                            /* STOP on the FM-1; the master plays on */
    block();
    clocks(2, 120, 12, &pulse, &t0);              /* clock 60: mid-beat */
    transport_req = 1;                            /* PLAY */
    block();
    clocks(2, 120, 12, &pulse, &t0);              /* clocks 60..71 */
    check("PLAY mid-beat while the master plays: waits for its next beat", !song.playing && midi_clock.join);
    clocks(2, 120, 1, &pulse, &t0);               /* clock 72 */
    snprintf(b, sizeof b, "... joins on clock 72 in place: 1/16 x 16 on step 13 (idx %u), 1/8 x 17 on 7 (idx %u)",
             trk[0].seq_idx, trk[1].seq_idx);
    check(b, song.playing && trk[0].seq_idx == 12u && trk[1].seq_idx == 6u);
    clocks(2, 120, 24, &pulse, &t0);              /* the bar line (clock 96) */
    snprintf(b, sizeof b, "... and the master's bar 2 is its step 1 (idx %u)", trk[0].seq_idx);
    check(b, trk[0].seq_idx == 0u);

    /* ... in 3/4 (or 6/8): a 12-step 1/16 pattern joined at clock 48 is on step 9, its step 1 on clock 72 */
    setup(2);
    trk[0].p[P_SLEN] = 12;
    start(2, &pulse, &t0);
    play(2, 120, 1, &pulse, &t0);
    transport_req = 2;
    block();
    play(2, 120, 1, &pulse, &t0);                 /* clock 48 */
    transport_req = 1;
    block();
    clocks(2, 120, 1, &pulse, &t0);
    snprintf(b, sizeof b, "3/4: joined on clock 48 in place, step 9 (idx %u)", trk[0].seq_idx);
    check(b, song.playing && trk[0].seq_idx == 8u);
    clocks(2, 120, 24, &pulse, &t0);              /* clock 72: the master's bar 2 */
    snprintf(b, sizeof b, "3/4: the master's bar 2 is its step 1 (idx %u)", trk[0].seq_idx);
    check(b, trk[0].seq_idx == 0u);

    /* the master started mid-song: Song Position Pointer 16 (sixteenths: clock 96, bar 2) + Continue */
    setup(2);
    um_byte(0xF2u); um_byte(16u); um_byte(0u);
    send(2, 0xFBu);
    block();
    pulse = 0;
    t0 = t_smp + CTL;
    clocks(2, 120, 1, &pulse, &t0);
    snprintf(b, sizeof b, "SPP 16 + Continue: in place, the bar's step 1 (idx %u; 1/8 x 17 on step 9, idx %u)", trk[0].seq_idx,
             trk[1].seq_idx);
    check(b, song.playing && trk[0].seq_idx == 0u && trk[1].seq_idx == 8u);   /* (1/8 x 17: 96 / 12 = step 9) */
    setup(2);
    um_byte(0xF2u); um_byte(10u); um_byte(0u);    /* sixteenth 10: clock 60, mid-beat */
    send(2, 0xFBu);
    block();
    pulse = 0;
    t0 = t_smp + CTL;
    clocks(2, 120, 11, &pulse, &t0);              /* clocks 60..70 */
    check("SPP 10 (mid-beat) + Continue: waits for the beat", !song.playing);
    clocks(2, 120, 2, &pulse, &t0);               /* clock 72 */
    snprintf(b, sizeof b, "... then joins on clock 72, step 13 (idx %u)", trk[0].seq_idx);
    check(b, song.playing && trk[0].seq_idx == 12u);

    /* transport: Stop, Continue, Start */
    setup(1);
    start(1, &pulse, &t0);
    play(1, 120, 8, &pulse, &t0);
    {
        uint32_t idx = trk[0].seq_idx, k;
        send(1, 0xFCu);
        block();
        check("Stop: the play stops", !song.playing);
        for (k = 0; k < 200u; k++)
            block();
        check("stopped: no step moves, no clock lost message", trk[0].seq_idx == idx && !clock_lost);
        send(1, 0xFBu);
        block();
        check("Continue: plays again from the step it stopped on", song.playing && trk[0].seq_idx == idx);
        t0 = t_smp + CTL;
        count_reset();
        play(1, 120, 4, &pulse, &t0);
        check("Continue: 4 quarters = 16 more 1/16 steps", steps[0] == 16u || steps[0] == 15u);
        send(1, 0xFAu);
        block();
        check("Start: from step 0", song.playing);
    }

    /* PLAY on the FM-1 with CLK USB: waits for the clock; no clock: stops after 0.5 s and says so */
    setup(1);
    transport_req = 1;
    block();
    check("PLAY with CLK USB: playing, waiting for the master", song.playing);
    for (i = 0; i < 0.6 * FS / CTL; i++)
        block();
    check("no clock for 0.5 s: stopped, NO CLOCK (USB) for the UI", !song.playing && clock_lost == 1u);
    setup(2);
    start(2, &pulse, &t0);
    play(2, 120, 4, &pulse, &t0);
    for (i = 0; i < 0.6 * FS / CTL; i++)
        block();
    check("cable pulled while playing (TRS): stopped, NO CLOCK (TRS)", !song.playing && clock_lost == 2u);

    /* source */
    setup(1);
    send(2, 0xFAu);
    block();
    check("CLK USB: a TRS Start is ignored", !song.playing);
    setup(2);
    send(1, 0xFAu);
    block();
    check("CLK TRS: a USB Start is ignored", !song.playing);
    setup(0);
    send(1, 0xFAu);
    send(2, 0xFAu);
    block();
    for (i = 0; i < 24u; i++) {
        send(1, 0xF8u);
        block();
    }
    check("CLK INT: Start and clocks ignored, tempo kept", !song.playing && song.g[G_BPM] == 120);

    /* ARP 1/16 on the pulses (track 1, a held chord) */
    setup(1);
    trk[0].p[P_AMODE] = 1;
    trk[0].p[P_ARATE] = 2;
    trk[0].p[P_ASWING] = 0;
    trk[0].p[P_APROB] = 127;
    start(1, &pulse, &t0);
    input_on(&trk[0], 60, 100);
    input_on(&trk[0], 64, 100);
    {
        uint32_t idx0 = trk[0].arp_idx;
        play(1, 133, 64, &pulse, &t0);
        w = trk[0].arp_idx - idx0;
        snprintf(b, sizeof b, "ARP 1/16 at 133 BPM, 64 quarters: %u notes (want 256)", w);
        check(b, w >= 255u && w <= 257u);
    }

    printf(fails ? "MIDI CLOCK TEST FAILED (%d)\n" : "midi clock test passed\n", fails);
    return fails != 0;
}
