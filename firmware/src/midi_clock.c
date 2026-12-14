/* SPDX-License-Identifier: GPL-3.0-only
 * Adapted from MIDI clock contributions by ChanceTheMaker and keremimo (2026).
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
 * Phase preservation (Felucca PR #269): Felix Gebhard.
 * Modular One: Felucca 1.8.4's midi_clock.c, without the parts Modular One has not (the metronome, NUDGE,
 * the motion recorder); Copyright (C) 2026 Alexis Arakis. */
/* Audio ISR state (seq.c events_block). Input timestamps (usb.c midi_in_ms) keep USB / TRS jitter outside the
 * render loop. pos / rendered use fixed musical units (MIDI_CLOCK_GRID per quarter), independent of BPM: the
 * sequencers and ARPs convert them with fractional carries (seq.c midi_grid_advance), so a tempo change cannot
 * change the clock's accumulated musical phase. */
static struct {
    uint32_t pos, rendered, last_ms, start_ms, interval_ms;
    uint32_t pulse_units, interp_q8, tempo_ms;
    uint32_t avg_q8;                               /* 0.5.2: the smoothed quarter-of-a-beat, ms Q8 */
    uint32_t mpos, mlast_ms;                       /* 0.5.5: the master's clocks since its Start (while it runs) */
    uint8_t mode, have_pulse, tempo_valid, tempo_n, jump;
    uint8_t mrun, mpos_ok, join;                   /* master running, its position known, PLAY waiting for a beat */
    uint8_t spp_new;
    uint32_t spp;                                  /* 0.5.7: the master's Song Position Pointer (sixteenths) */
} midi_clock;

static __attribute__((noinline)) void midi_clock_transport(uint32_t status, uint32_t ms)
{
    if (status == 0xFAu) {                         /* Start: step zero */
        midi_clock.pos = midi_clock.rendered = 0;
        midi_clock.have_pulse = midi_clock.tempo_valid = 0;
        midi_clock.avg_q8 = 0;
        midi_clock.jump = 0;
        midi_clock.interval_ms = 0;
        midi_clock.start_ms = ms;
        seq_start();
    } else if (status == 0xFBu) {                  /* Continue: the steps where they were */
        midi_clock.pos = midi_clock.rendered;
        midi_clock.have_pulse = midi_clock.tempo_valid = 0;
        midi_clock.avg_q8 = 0;
        midi_clock.jump = 0;
        midi_clock.interval_ms = 0;
        midi_clock.start_ms = ms;
        song.playing = 1;
    } else if (status == 0xFCu) {
        seq_stop();
    }
}

static uint32_t midi_clock_scale(uint32_t value, uint32_t new_period, uint32_t old_period)
{
    return (uint32_t)(((uint64_t)value * new_period + old_period / 2u) / old_period);
}

static uint32_t midi_clock_period(uint32_t quarter, uint32_t div)
{
    return quarter / DIV_DEN[div % 6u];
}

static uint32_t midi_clock_scale_phase(uint32_t value, uint32_t new_period, uint32_t old_period, midi_grid_t *grid)
{
    uint64_t phase = (uint64_t)value * MIDI_CLOCK_GRID + grid->remainder;
    phase = (phase * new_period + old_period / 2u) / old_period;
    grid->remainder = (uint32_t)(phase % MIDI_CLOCK_GRID);
    return (uint32_t)(phase / MIDI_CLOCK_GRID);
}

static __attribute__((noinline)) void midi_clock_pulse(uint32_t ms)
{
    if (!midi_clock.tempo_valid) {
        midi_clock.tempo_valid = 1;
        midi_clock.tempo_ms = ms;
        midi_clock.tempo_n = 0;
    } else if (++midi_clock.tempo_n == 6u) {
        uint32_t dt = ms - midi_clock.tempo_ms;
        midi_clock.tempo_ms = ms;
        midi_clock.tempo_n = 0;
        /* Six clocks are a quarter of a beat (40..240 BPM). Reject gaps and corrupt bursts. */
        if (dt >= 62u && dt <= 375u) {
            /* 0.5.2: whole ms over six clocks jitter by about 1 %, and every new measure moved the delay (a
             * wobble) and the BPM shown (+-1). The measure is now averaged over about 32 of them, and kept
             * until it moves by more than 0.5 %; a real tempo change (more than 3 %, two measures in a row) is
             * followed at once. */
            uint32_t dq = dt << 8, old_beat = beat_samples(), new_beat, diff;
            if (!midi_clock.avg_q8 || (dq > midi_clock.avg_q8 ? dq - midi_clock.avg_q8 : midi_clock.avg_q8 - dq) >
                                          midi_clock.avg_q8 / 32u) {
                if (!midi_clock.avg_q8 || ++midi_clock.jump >= 2u) {   /* twice in a row: a new tempo */
                    midi_clock.avg_q8 = dq;
                    midi_clock.jump = 0;
                }
            } else {
                midi_clock.jump = 0;
                midi_clock.avg_q8 = midi_clock.avg_q8 - (midi_clock.avg_q8 >> 5) + (dq >> 5);
            }
            new_beat = (uint32_t)((uint64_t)FS * midi_clock.avg_q8 / (250u << 8));
            diff = new_beat > old_beat ? new_beat - old_beat : old_beat - new_beat;
            if (midi_beat_samples && diff * 200u <= old_beat)
                new_beat = old_beat;                       /* within 0.5 %: hold, nothing moves */
            if (song.playing && new_beat != old_beat) {
                uint32_t i;
                /* Keep each track's fractional step phase when the master changes tempo:
                 * the next pulse then lands on its new boundary. */
                for (i = 0; i < NTRK; i++) {
                    uint32_t div = (uint32_t)trk[i].p[P_SDIV];
                    uint32_t old_period = midi_clock_period(old_beat, div), new_period = midi_clock_period(new_beat, div);
                    if (trk[i].seq_pos < 0x7FFFFFFFu)
                        trk[i].seq_pos = midi_clock_scale_phase(trk[i].seq_pos, new_period, old_period, &midi_seq_grid[i]);
                    if (trk[i].seq_off)
                        trk[i].seq_off = midi_clock_scale(trk[i].seq_off, new_period, old_period);
                }
                for (i = 0; i < NPART; i++) {
                    uint32_t div = (uint32_t)trk[i].p[P_ARATE];
                    uint32_t old_period = midi_clock_period(old_beat, div), new_period = midi_clock_period(new_beat, div);
                    if (trk[i].arp_pos < 0xFFFFFFFu)
                        trk[i].arp_pos = midi_clock_scale_phase(trk[i].arp_pos, new_period, old_period, &midi_arp_grid[i]);
                    if (trk[i].arp_off)
                        trk[i].arp_off = midi_clock_scale(trk[i].arp_off, new_period, old_period);
                }
            }
            midi_beat_samples = new_beat;
            {   /* the screen's BPM, from the average: moves when it is 0.6 BPM away from what it shows */
                int32_t b100 = (int32_t)(1500000u * 256u / midi_clock.avg_q8), shown = song.g[G_BPM] * 100;
                if (b100 - shown > 60 || shown - b100 > 60)
                    song.g[G_BPM] = (int16_t)clamp((b100 + 50) / 100, 40, 240);
            }
        }
    }
    if (song.playing) {
        if (!midi_clock.have_pulse) {
            /* Enter a fresh start before later clocks in the same queue are consumed:
             * the start sentinel must not discard their progress. */
            uint32_t i;
            for (i = 0; i < NTRK; i++)
                seq_tick(&trk[i], 0);
            for (i = 0; i < NPART; i++)
                if (trk[i].arp_pos == 0xFFFFFFFu)
                    arp_tick(&trk[i], 0, 0);
        }
        if (midi_clock.have_pulse) {
            uint32_t interval = ms - midi_clock.last_ms;
            if (interval >= 8u && interval <= 80u)
                midi_clock.interval_ms = interval;
            midi_clock.pos += MIDI_CLOCK_GRID / 24u;
        }
        midi_clock.have_pulse = 1;
    }
    midi_clock.pulse_units = MIDI_CLOCK_GRID / 24u;
    if (!midi_clock.interval_ms)
        midi_clock.interval_ms = beat_samples() * 1000u / ((uint32_t)FS * 24u);
    if (!midi_clock.interval_ms)
        midi_clock.interval_ms = 1u;
    midi_clock.interp_q8 = midi_clock.pulse_units * 256u / midi_clock.interval_ms;
    midi_clock.last_ms = ms;
}

/* this block's advance, in MIDI_CLOCK_GRID units: interpolated towards the next pulse, never across it */
static uint32_t midi_clock_advance(uint32_t now)
{
    uint32_t target, elapsed, offset, n;
    if (!midi_clock.have_pulse)
        return 0;
    elapsed = now - midi_clock.last_ms;
    if (elapsed > midi_clock.interval_ms)
        elapsed = midi_clock.interval_ms;
    offset = elapsed * midi_clock.interp_q8 >> 8;
    if (offset >= midi_clock.pulse_units)
        offset = midi_clock.pulse_units - 1u;
    target = midi_clock.pos + offset;
    n = (int32_t)(target - midi_clock.rendered) > 0 ? target - midi_clock.rendered : 0u;
    if (n > MIDI_CLOCK_GRID / 2u)
        n = MIDI_CLOCK_GRID / 2u;
    midi_clock.rendered += n;
    return n;
}
