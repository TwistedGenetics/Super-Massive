// Horizon for the Akai MPC Sample (Knob FX) - a thin wrapper around the same
// engine as the microKORG 2 unit (core/horizon_engine.h).
//
// Copyright (c) 2026 TwistedGenetics. BSD-3-Clause, see LICENSE.
//
// Signal path:  in -> Horizon engine (diffusers -> 8-line feedback network ->
//               tone -> dry/wet mix) -> out
//
// Knobs:        Mix    Decay (the engine's Feedback)    Time (synced, then ms)
// SHIFT:        Mode   Tone                             Mod
//
// The synth's other two controls, Warp and Density, have no knob here: each
// mode has a fixed setting (kModeShape), from the starter settings in the README.
//
// Parameter ids, order and the uid are permanent once projects use them:
// append new parameters at the end.

#define HORIZON_SAMPLE_RATE 44100.f  // the MPC's fixed rate; must match in every file
#define HORIZON_SMOOTH                // no clicks when the Mod or Mode knob turns

#include "mpc_plugin.h"

#include "../../../core/horizon_engine.h"
#include "../../../core/horizon_sync.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace {

struct ModeShape { float warp, density; };

// In kModes order.
constexpr ModeShape kModeShape[horizon::kNumModes] = {
    {0.70f, 0.90f},  // Room
    {0.85f, 0.95f},  // Hall
    {0.55f, 0.45f},  // Halo
    {0.70f, 0.70f},  // Swell
    {0.80f, 0.85f},  // Abyss
    {0.60f, 0.50f},  // EchoVerb
    {0.50f, 0.60f},  // Orbit
    {0.30f, 0.20f},  // Prism
    {0.00f, 0.15f},  // Pong
    {0.00f, 0.10f},  // Dub
};

// Time knob: the first 40 % steps through the 13 tempo divisions, the rest is
// 10..1250 ms on a log curve. Returns a Time value as in horizon_sync.h.
constexpr float kSyncZone = 0.4f;
int timeFromKnob(float x) {
  using namespace horizon;
  if (x < kSyncZone)
    return kTimeParamMin + std::min((int)(x / kSyncZone * kNumSyncDivs), kNumSyncDivs - 1);
  const float ms = kMinTimeMs * powf(kMaxTimeMs / kMinTimeMs, (x - kSyncZone) / (1.f - kSyncZone));
  return std::min((int)(ms + 0.5f), kTimeParamMax);
}
constexpr float kTimeDefault = 0.8584f;  // 400 ms, the synth's default

// Checked on the bits, so no compiler flag can remove it.
bool finiteBits(float x) {
  uint32_t u;
  std::memcpy(&u, &x, 4);
  return (u & 0x7F800000u) != 0x7F800000u;
}

}  // namespace

class Horizon : public mpc::Plugin {
 public:
  enum Params { kMix, kDecay, kTime, kMode, kTone, kMod, kNumParams };

  static mpc::PluginInfo makeInfo() {
    mpc::PluginInfo i;
    i.name = "Horizon";
    i.vendor = "Twisted Genetics";
    i.uniqueId = MPC_FOURCC('T', 'G', 'h', 'z');  // == "uid" in plugin.json
    i.version = 110;                              // 0.1.1
    i.isInstrument = false;
    i.numInputs = 2;
    i.numOutputs = 2;
    i.tailSamples = 0;  // unknown: depends on Decay, can be endless
    return i;
  }

  Horizon() : mpc::Plugin(makeInfo()), mem_(new int16_t[horizon::kMemSamples]()) {
    using namespace mpc;
    // Units are part of the value text (formatValue), so the unit label stays empty.
    // The host nudges parameter 0 on every load. Mix is only read inside
    // process(), so the nudge is silent.
    addParam(floatParam("mix", "Mix", 0.f, 100.f, 35.f, "", 0));
    addParam(floatParam("decay", "Decay", 0.f, 100.f, 70.f, "", 0));
    addParam(floatParam("time", "Time", 0.f, 1.f, kTimeDefault, "", 4));
    std::vector<std::string> modes;
    for (const horizon::ModeDef &m : horizon::kModes) modes.push_back(m.name);
    addParam(choiceParam("mode", "Mode", modes, horizon::kModeHall));
    addParam(floatParam("tone", "Tone", -100.f, 100.f, 0.f, "", 0));
    addParam(floatParam("mod", "Mod", 0.f, 100.f, 30.f, "", 0));
    if (numParams() != kNumParams) mpc::log("Horizon: parameter count mismatch");
    engine_.init(mem_.get());
  }

  // Called on resume and after a project load: start silent, already at the
  // saved settings (no fade or pitch glide from the defaults).
  void reset() override {
    std::memset(mem_.get(), 0, horizon::kMemBytes);
    engine_.reset();
    applyParams(120.0, false, true);
    engine_.prime();
  }

  void process(mpc::ProcessContext &ctx) override {
    applyParams(ctx.transport.bpm, ctx.transport.valid && ctx.transport.tempoValid, false);

    const float *inL = ctx.inputs[0], *inR = ctx.inputs[1];
    float *outL = ctx.outputs[0], *outR = ctx.outputs[1];
    float in[2 * kChunk], out[2 * kChunk];
    bool ok = true;

    // Fixed small chunks: the engine smooths its gains once per call, so the
    // sound and the knob smoothing don't depend on the MPC's buffer size.
    for (int pos = 0; pos < ctx.numFrames;) {
      const int n = std::min(kChunk, ctx.numFrames - pos);
      smoothTone((float)n);
      for (int i = 0; i < n; ++i) {
        const float l = inL[pos + i], r = inR[pos + i];
        in[2 * i] = finiteBits(l) ? l : 0.f;
        in[2 * i + 1] = finiteBits(r) ? r : 0.f;
      }
      engine_.process(in, out, (size_t)n);
      for (int i = 0; i < n; ++i) {
        outL[pos + i] = out[2 * i];
        outR[pos + i] = out[2 * i + 1];
      }
      ok = ok && finiteBits(out[2 * n - 2]) && finiteBits(out[2 * n - 1]);
      applyShape();  // the engine may just have switched mode
      pos += n;
    }
    if (!ok) {  // safety net: never leave a broken value in the loop
      std::memset(outL, 0, sizeof(float) * (size_t)ctx.numFrames);
      std::memset(outR, 0, sizeof(float) * (size_t)ctx.numFrames);
      reset();
    }
  }

  bool formatValue(int index, float v, std::string &out) override {
    char b[16];
    switch (index) {
      case kMix:
      case kDecay:
      case kMod: std::snprintf(b, sizeof(b), "%d%%", (int)std::lround(v)); break;
      case kTone: {
        const int t = (int)std::lround(v);
        std::snprintf(b, sizeof(b), t > 0 ? "+%d" : "%d", t);
        break;
      }
      case kTime: {
        const int t = timeFromKnob(v);
        const horizon::SyncDiv *d = horizon::timeParamDiv(t);
        if (d) std::snprintf(b, sizeof(b), "%s", d->name);
        else std::snprintf(b, sizeof(b), "%d ms", t);
        break;
      }
      default: return false;
    }
    out = b;
    return true;
  }

 private:
  static constexpr int kChunk = 64;

  // Warp and Density follow the mode that is sounding, so they change only
  // while the engine has faded the wet signal out.
  void applyShape() {
    const int m = engine_.mode();
    if (m == shapeMode_) return;
    shapeMode_ = m;
    engine_.setWarp(kModeShape[m].warp);
    engine_.setDensity(kModeShape[m].density);
    engine_.settle();
  }

  // The engine sets its Tone filters instantly, so glide the knob here (~25 ms).
  void smoothTone(float frames) {
    const float target = get(kTone) * 0.01f;
    if (tone_ == target) return;
    tone_ += (target - tone_) * std::min(1.f, frames / (0.025f * HORIZON_SAMPLE_RATE));
    if (std::fabs(target - tone_) < 0.002f) tone_ = target;
    engine_.setTone(tone_);
  }

  void applyParams(double bpm, bool bpmValid, bool all) {
    // Ignore tiny tempo wobbles so synced delays don't keep gliding in pitch.
    if (bpmValid && std::fabs(bpm - bpm_) >= 0.05) bpm_ = (float)bpm;

    engine_.setMix(get(kMix) * 0.01f);
    const int mode = getInt(kMode);
    engine_.setMode(mode);
    if (all) {
      shapeMode_ = mode;
      engine_.setWarp(kModeShape[mode].warp);
      engine_.setDensity(kModeShape[mode].density);
    } else {
      applyShape();
    }

    // Only when something moved: these make the engine recompute its targets.
    const float decay = get(kDecay) * 0.01f, mod = get(kMod) * 0.01f;
    const float ms = horizon::timeParamToMs(timeFromKnob(get(kTime)), bpm_);
    if (all || decay != decay_) engine_.setFeedback(decay_ = decay);
    if (all) engine_.setTone(tone_ = get(kTone) * 0.01f);
    if (all || mod != mod_) engine_.setMod(mod_ = mod);
    if (all || ms != ms_) engine_.setTimeMs(ms_ = ms);
  }

  std::unique_ptr<int16_t[]> mem_;  // 1 MB of delay lines
  horizon::Engine engine_;
  float bpm_ = 120.f, decay_ = -1.f, tone_ = 0.f, mod_ = -1.f, ms_ = -1.f;
  int shapeMode_ = -1;
};

MPC_PLUGIN_ENTRY(Horizon)
