# Ear Trainer

**Ear training for the M-VAVE FM-1, in levels.** The FM-1 plays a question, you answer on its keys, and eight right
answers in a round of ten open the next level. Your levels and best streaks are saved.

<p align="center"><img src="docs/screen.png" width="240" alt="Ear Trainer's screen after a round: 8 OUT OF 10, LEVEL UP!"></p>

> **Status: 0.2, a first playable build.** Tested in the host build (`tests/run_host.sh`), not yet on a real FM-1.
> Installing firmware is at your own risk; hold **OCT-** while switching on for the USB rescue. Package identity
> `FM-1_946650`.

**Try it in your browser**, no FM-1 needed, in Joakim Eriksson's
[FM-1 emulator](https://joakimeriksson.github.io/fm1-emu/?package=https://chughes87.github.io/fm1-ear-trainer/install/ear-trainer.fwsc&name=Ear%20Trainer)
(once GitHub Pages serves `docs/` for this repository).

**Install it** from Chrome or Edge with the FM-1 plugged in by USB: `docs/install/` is the web installer (GitHub
Pages), or `python3 tools/fm1_install.py build/ear-trainer.fwsc`.

## The modes

### Intervals

Two notes play. Play the second one on the keys (the first one is lit, and pressing it again is free).

| Level | What it asks |
| --- | --- |
| 1 | octave or perfect 5th |
| 2 to 11 | one more each: perfect 4th, major 3rd, minor 3rd, major 6th, major 2nd, minor 7th, minor 6th, major 7th, minor 2nd, tritone |
| 12 | all twelve, going up or down |
| 13 | all twelve, both notes together: play the top one |

### Chords

The screen names a root and its key is lit; the root plays, then the chord. Play the chord from that root, its
notes one at a time or together, in any octave. A wrong note ends the question.

| Level | What it asks |
| --- | --- |
| 1 | major or minor |
| 2 | + diminished |
| 3 | + augmented |
| 4 | major, minor or dominant 7th |
| 5 | dominant 7th, major 7th or minor 7th |
| 6 | all seven |
| 7 | the four triads, inverted |
| 8 | all eight (with half-diminished 7th), inverted |

A miss plays the answer before the next question.

### Coming next

**Rhythm**: the FM-1 plays a bar over a click and you rebuild it on the keys as a 16-step grid, from quarter notes
to syncopation and two sounds.

## Controls

| | |
| --- | --- |
| **PRESETS** | the mode: INTERVALS, CHORDS |
| **KNOB 1** | the level, up to the highest one you have opened (a new round starts) |
| **SEL** | hear the question again |
| **PLAY** | show me: plays the answer (counts as a miss) |
| **EDIT** | FREE PLAY: pauses the lesson so the keys just play. Hold notes and the screen names them: a note, an interval (C4 TO E4, MAJOR 3RD) or a chord and its root (MINOR, ROOT E INVERTED). EDIT again goes back and plays the question again |
| **HOME** | a new round on this level |
| **OCT- OCT+** | the octave of the keys. The question moves with it and plays again, so you can train in any octave on purpose; every question stays on the keys of the octave you chose |
| **MASTER** | volume |

MIDI in over USB and the TRS jack: notes answer like the keys, so a bigger keyboard works too.

## Build

As [Khoomei](https://github.com/chughes87/khoomei-fm1) and Dinghy: Linux x86-64 (or Docker / WSL), Python 3 with
Pillow, the JieLi toolchain (`tools/get_toolchain.sh`) and three files of the JieLi AC79 SDK (see
[LICENSING.md](LICENSING.md)).

```sh
tests/run_host.sh                                   # the sound as build/host/dinghy.wav, the screen as PNGs
EAR_AUTO=5 tests/run_host.sh tests/scripts/ear.txt  # a simulated player, right 4 times in 5: a round, a level up
./build.sh                                          # -> build/ear-trainer.fwsc, identity FM-1_946650
sh tests/run_tests.sh
python3 tools/fm1_install.py build/ear-trainer.fwsc # over USB; asks before it writes
```

## Saved data

Ear Trainer keeps its levels under its own store tag ("EART"); it neither reads nor overwrites other firmwares'
projects or settings.

## Credits and licence

GPL-3.0-only. Built from [Khoomei](https://github.com/chughes87/khoomei-fm1), on
[Dinghy](https://github.com/zvenson/dinghy) by zvenson, itself on the platform of
[Felucca](https://github.com/hugelton/Felucca) (Leo Kuroshita, Hügelton Instruments) and
[SLOOP](https://github.com/isod89/sloop-fm1) (isod89), with genkigenki's SMK-37 layer. Details in
[LICENSING.md](LICENSING.md).
