Super-Massive

TASK: Port Super-Massive to my Akai MPC Sample as a Knob FX plugin.

- Repo: TwistedGenetics/Super-Massive. Keep the existing microKORG 2 build working.
- Target: stock firmware 1.4 or later, using Akai's official SDK: github.com/inmusic-software/mpc-plugin-builder-sdk. Read AGENTS.md and docs/knob-fx.md first.
- Limits: effect only, no custom screen, six controls (K1-K3, plus three with SHIFT).
- Reuse the existing DSP. Don't rewrite the sound.
- Suggested controls: K1 Mix, K2 Decay, K3 Size/Time. SHIFT: K1 Mode, K2 Tone, K3 Mod.
- Measure CPU early, before polishing. If it's too heavy, offer me a lighter version rather than quietly cutting quality.
- Check: long tails, high feedback staying stable, no clicks when turning knobs, no volume jumps, and whether the tail survives after a pad stops and with Resample Pad.
- Test in the SDK's host simulator and run its validator.
- Build on GitHub-hosted runners. I don't install compilers on my MacBook.

UPDATE 2026-12-31 (Jamie): work through without waiting for approval of the plan and controls; he'll tweak afterwards.

Build it and give me a test release with microSD install steps and a short test checklist. Don't claim it works on hardware until I've tested it.
