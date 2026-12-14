# Modular One

**A film-music firmware for the M-VAVE FM-1**, by Alexis Arakis ([Bungle Society](https://bunglesociety.com)).

Modular One turns the FM-1 into a small writing companion: a soft FM engine taken from the
Modular Town plugin, its delay, plate reverb and "island", a minimal interface in four
handheld-console greens, a window on Modular Town that follows the sound, and a MIDI player
that plays a whole piece inside the machine.

Modular One is a modified version of [Felucca](https://github.com/hugelton/Felucca) by
Leo Kuroshita (Hügelton Instruments). It is not made, endorsed or supported by
Hügelton Instruments or by M-VAVE.

> **Beta.** It runs on the author's FM-1 and has not been tested on other units yet.
> Installing custom firmware is at your own risk. Read "Before installing" first.

## What's inside

- **TOWN engine**: carrier, modulator with feedback, detunable second modulator, soft low-pass.
  40 presets in five families, made for writing film music: SOUFFLES (pads), KEYS (soft electric
  pianos), LUMIERES (felted bells), OMBRES (lows and tension), NEON (80's film synths).
- **Modular Town effects**: stereo ping-pong delay, "80's" plate reverb, and the island
  (a shimmering cloud on the whole mix).
- **Controls**: BRIL (brightness), MONT (rise), NUIT (night: darker, longer tails), ILE (island on/off).
- **The window**: Modular Town across the water; the hour, the light and the water follow the sound.
  Also used as a screen saver.
- **The tape player**: hold OCT- and OCT+ together for 1 second. It plays your songs (MIDI files
  sent from the computer) and your sketches, one after the other and round again, on the current sound, with a
  reel-to-reel tape recorder on screen. Hold SEQ to see the list of songs and sketches (playing or not): KNOB 1 chooses, REC twice erases a sketch,
  letting go of SEQ plays the choice. OCT+ next, OCT- back to the
  start, OCT- twice the previous one. You can play over it. Same gesture or HOME to stop.
  A first song to try: `examples/01_satie_gymnopedie_1.mid` (Erik Satie, public domain).
- **The sketchbook**: the FM-1 always listens. Liked what you just played? Hold REC: it keeps your
  last phrase (from the first note after 4 s of silence) as a sketch. Hold REC again: one phrase
  further back. Sketches stay after power-off and join the player.
- **The Carnet app** ([online](https://bunglesociety.github.io/modular-one/carnet/), or `web/carnet.html`, in Chrome): drop MIDI files, order and rename them, send
  them to the FM-1; listen to your sketches, export them as MIDI, erase them, turn them into songs.
- **`tools/fm1_songs.py`**: the same from the command line: send your songs (`load folder/`), get your sketches back as MIDI files
  (`sketches folder/`).
- **MIDI sync** (0.5, 0.5.9): the FM-1 follows another machine's tempo (a drum machine, a groovebox, a DAW...).
  GLO page (GLOBAL), **CLK**: INT (its own tempo), USB or TRS (the jack). The sequencer, the arpeggiator, the delay
  and the slicer follow the master's clock without drifting, and its Start, Stop and Continue. A master started
  mid-song (Song Position + Continue) is joined in place; PLAY on the FM-1 while the master plays joins it on its
  next beat, every track on the step it would be on (any metre). The master's tempo is shown underlined at the
  top right; the PLAY light beats with it. If the clock stops for more than half a second, the play stops
  ("NO CLOCK"). The tape player and the sketchbook keep their own time. Pocket Operators (audio pulse sync) are
  not supported.
- Three synth tracks. Felucca's drum track is removed.

Full details (pages, knobs, technical notes): [MODULAR_TOWN.md](MODULAR_TOWN.md).

## Installing

**The easy way: [bunglesociety.github.io/modular-one](https://bunglesociety.github.io/modular-one/)**,
in Chrome or Edge on a computer. Connect the FM-1 by USB, click Install, wait about two minutes.
The same site has the **Carnet** app for your songs and sketches.

**Recent FM-1s** (sold from late 2026, the logo printed on the front) have another flash chip (UC25HQ80, JEDEC
0xB36014; the first units: Puya P25Q80, 0x856014). Modular One recognises both from 0.3 on
(compatible, as upstream Felucca and other firmwares; not yet tested by the author on a recent unit: reports welcome). On a recent FM-1, 0.1 and
0.2 kept nothing and refused updates: hold OCT- and OCT+ 5 seconds (download mode) and recover it with a rescue tool.

Before installing:

1. Plug the USB cable **directly** into the computer, no hub. Keep the computer awake.
2. Your own presets from the official firmware are lost (they cannot be exported).
3. If an install fails and the FM-1 no longer starts, the recovery tool is
   [FM-1-transporter](https://github.com/kurogedelic/FM-1-transporter).

**From a terminal** instead: download `modular-one-0.5.9.fwsc` (Releases page, or
`docs/firmware/` in this repository), then:

```
pip3 install mido python-rtmidi
python3 tools/fm1_install.py --info
python3 tools/fm1_install.py modular-one-0.5.9.fwsc
```

`--info` only finds the FM-1 and writes nothing.

**Going back**: reinstall the official firmware with M-VAVE's M-UPGRADE tool (m-vave.com, Downloads).

SHA-256 of `modular-one-0.5.9.fwsc`:
`00e478b5e6001ce77fc6cdccf4dbf99406ad70868801a06f21a651936c30305a`

## Building from source

Same as Felucca: see [BUILDING.md](BUILDING.md). A French guide for macOS is in
[docs/GUIDE_FR.md](docs/GUIDE_FR.md).

## Licence and credits

- Code: **GPL-3.0-only**, as Felucca (see `LICENSE` and `LICENSING.md`). The complete source of
  this firmware is in this repository.
- Felucca: Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments. Felucca's own
  README is kept in [README_FELUCCA.md](README_FELUCCA.md).
- Modular One changes: Copyright (C) 2026 Alexis Arakis, released under GPL-3.0-only.
- The MIDI sync comes from Felucca 1.8.4 (`firmware/src/midi_clock.c`): contributions by ChanceTheMaker and
  keremimo, phase preservation by Felix Gebhard (Felucca PR #269). From Felucca too (0.5.7): the screen setup of
  recent FM-1 panels (1.8.4, with foomatic), the TRS input read on receive events only (#264, Mario Faúndez
  Vidal), the key scan and TRS timestamps going on during audio renders (1.0, #258).
- Third-party material keeps its own licence, listed in `LICENSING.md`.
- "Felucca" and "Hügelton Instruments" are names of Hügelton Instruments.
  "M-VAVE" and "FM-1" are trademarks of their respective owners.

Français : [LISEZMOI.md](LISEZMOI.md)
