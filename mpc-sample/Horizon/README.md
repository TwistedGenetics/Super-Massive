# Horizon for the Akai MPC Sample

The same engine as the microKORG 2 unit, as a **Knob FX** plugin for stock firmware 1.4.0 or later, built with [Akai's official SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk).

**Status: test release. Passes Akai's simulator and validator and our own tests; not yet confirmed on a real MPC Sample.**

Install steps: [INSTALL.txt](../INSTALL.txt) (also in the zip).

## Controls

| Knob | Normal | With SHIFT |
|---|---|---|
| K1 | **Mix** 0–100 % | **Mode** Room, Hall, Halo, Swell, Abyss, EchoVerb, Orbit, Prism, Pong, Dub |
| K2 | **Decay** 0–100 % (the synth's Feedback) | **Tone** −100 darker … +100 thinner |
| K3 | **Time** 1/32 … 1/2D, then 10–1250 ms | **Mod** 0–100 % |

- **Time**: the first 40 % of the knob steps through 13 tempo divisions, the rest is milliseconds. A division longer than 1.25 s plays at half length, so it stays on the beat. Turning it bends the pitch like tape; that is the sound of the effect.
- **Dub** feeds back on itself with Decay near the top. It is limited, but it gets loud and does not stop until Decay comes down.

### Differences from the synth version

- **Warp** and **Density** have no knob. Each mode has a fixed value (`kModeShape` in `src/Horizon.cpp`):

| | Room | Hall | Halo | Swell | Abyss | EchoVerb | Orbit | Prism | Pong | Dub |
|---|---|---|---|---|---|---|---|---|---|---|
| Warp | 70 | 85 | 55 | 70 | 80 | 60 | 50 | 30 | 0 | 0 |
| Density | 90 | 95 | 45 | 70 | 85 | 50 | 60 | 20 | 15 | 10 |

- Mix is 0–100 % (no inverted wet).
- The Mod, Tone and Mode knobs are smoothed (`HORIZON_SMOOTH`). A mode change dips the tail for about 75 ms instead of leaving a click or chirp in it.
- Runs at the MPC's 44.1 kHz. With the same settings the output matches the original engine to −65 dB or better.

## Test checklist (on the MPC Sample)

Save your project first.

- [ ] **Loads**: Horizon is at the bottom of FX Select; six knobs show the right names and values.
- [ ] **CPU**: every mode with Decay 90 and Mod 100 while a full pattern plays. No crackles or dropouts.
- [ ] **Pad stops**: Abyss, Decay 90, Mix 60. Hit a pad once and let go. Does the tail ring out, or get cut?
- [ ] **Transport stops**: same, but press Stop. Tail rings out or cut?
- [ ] **Resample Pad**: resample a short hit with Horizon on. Does the new sample include the tail, or end where the dry hit ended?
- [ ] **Knobs**: turn all six slowly and fast while a tail rings. No clicks (Time bends pitch, that's intended).
- [ ] **Decay 100**: Hall and Orbit hold; Dub builds up but stays under control.
- [ ] **Sync**: Pong with Time at 1/8 lands on the beat; change the tempo and it follows.
- [ ] **Save and reload** the project: settings come back.

The pad, transport and resample questions depend on how the MPC Sample's firmware runs effects. The simulator can't answer them.

## CPU

About a third of the time of Akai's own Cathedral reverb example in the same simulator (0.24 % against 0.68 % of real time on a Cortex-A78). The MPC Sample's processor is much slower than that, so only the hardware test gives the real figure.

## Building

GitHub Actions (`.github/workflows/mpc-sample.yml`) builds, validates and tests every push that touches this folder or `core/`, and publishes a pre-release when `version` in `Horizon/plugin.json` changes. The microKORG 2 build is separate and unaffected: everything MPC-specific in `core/` is behind `HORIZON_SMOOTH` and `HORIZON_SAMPLE_RATE`.
