// Tests the built MPC plugin through its real VST2 entry point, the way the
// MPC calls it (in place, 44.1 kHz).
//
//   ./mpc_test <native plugin .so> [outdir for WAVs]
//
// Covers what Akai's host_sim doesn't: long tails, runaway feedback, clicks
// when knobs turn, level jumps between modes, the tail after the input stops,
// and a clean restart. "Pad stops" here means silence arriving at the input;
// whether the MPC Sample keeps calling the effect then can only be heard on it.

#include <dlfcn.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "mpc_vst2_abi.h"

static const float SR = 44100.f;
enum { Mix, Decay, Time, Mode, Tone, Mod };
static const char *kNames[] = {"Room", "Hall", "Halo", "Swell", "Abyss",
                               "EchoVerb", "Orbit", "Prism", "Pong", "Dub"};
static int g_fail = 0, g_pass = 0;
#define CHECK(ok, ...) do { if (ok) ++g_pass; else { ++g_fail; printf("FAIL  "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static VstTimeInfo g_time;
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) {
  if (op == audioMasterVersion) return 2400;
  if (op == audioMasterGetTime) return (VstIntPtr)&g_time;
  return 0;
}

typedef AEffect *(*Entry)(audioMasterCallback);
static Entry g_entry;

struct Fx {
  AEffect *e;
  Fx() {
    e = g_entry(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0);
    e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, SR);
    e->dispatcher(e, effSetBlockSize, 0, 512, nullptr, 0);
  }
  ~Fx() { e->dispatcher(e, effClose, 0, 0, nullptr, 0); }
  void resume() { e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0); }
  void suspend() { e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); }
  void set(int p, float v) { e->setParameter(e, p, v); }
  void mode(int m) { set(Mode, m / 9.f); }
  std::string text(int p) { char b[64] = {}; e->dispatcher(e, effGetParamDisplay, p, 0, b, 0); return b; }
};

typedef std::vector<float> Buf;  // interleaved stereo
// Runs `in` through the plugin; `knob` is called before every block with the time in s.
static Buf run(Fx &fx, const Buf &in, int block, std::function<void(float)> knob = nullptr) {
  Buf out(in.size());
  std::vector<float> l(block), r(block);
  const int N = (int)in.size() / 2;
  for (int p = 0; p < N; p += block) {
    const int n = std::min(block, N - p);
    if (knob) knob(p / SR);
    for (int i = 0; i < n; ++i) { l[i] = in[2 * (p + i)]; r[i] = in[2 * (p + i) + 1]; }
    float *b[2] = {l.data(), r.data()};
    fx.e->processReplacing(fx.e, b, b, n);
    for (int i = 0; i < n; ++i) { out[2 * (p + i)] = l[i]; out[2 * (p + i) + 1] = r[i]; }
  }
  return out;
}

static uint32_t g_rng = 1;
static float rnd() { g_rng = g_rng * 1664525u + 1013904223u; return (int32_t)g_rng / 2147483648.f; }
static Buf silence(float s) { return Buf((size_t)(s * SR) * 2, 0.f); }
static Buf noise(float s, float amp) { Buf b = silence(s); for (float &x : b) x = amp * rnd(); return b; }
static Buf chord(float s, float amp) {
  Buf b = silence(s);
  const float f[3] = {110.f, 164.8f, 220.f};
  for (size_t i = 0; i < b.size() / 2; ++i) {
    float v = 0;
    for (float h : f) v += sinf(6.2831853f * fmodf(h * i / SR, 1.f));
    b[2 * i] = b[2 * i + 1] = amp / 3 * v * std::min(1.f, i / (0.05f * SR));
  }
  return b;
}
static void append(Buf &a, const Buf &b) { a.insert(a.end(), b.begin(), b.end()); }

static bool finite(const Buf &b) {
  for (float x : b) { uint32_t u; memcpy(&u, &x, 4); if ((u & 0x7F800000u) == 0x7F800000u) return false; }
  return true;
}
static float peak(const Buf &b, float t0 = 0, float t1 = 1e9f) {
  float p = 0;
  for (size_t i = (size_t)(t0 * SR) * 2; i < b.size() && i < (double)t1 * SR * 2; ++i) p = std::max(p, fabsf(b[i]));
  return p;
}
static float rmsDb(const Buf &b, float t0, float t1) {
  double s = 0; size_t n = 0;
  for (size_t i = (size_t)(t0 * SR) * 2; i < b.size() && i < (size_t)(t1 * SR) * 2; ++i, ++n) s += (double)b[i] * b[i];
  return 10.f * log10f((float)(s / std::max<size_t>(n, 1)) + 1e-14f);
}
static float dcOf(const Buf &b, float t0, float t1) {
  double s = 0; size_t n = 0;
  for (size_t i = (size_t)(t0 * SR) * 2; i < b.size() && i < (size_t)(t1 * SR) * 2; i += 2, ++n) s += b[i];
  return fabsf((float)(s / std::max<size_t>(n, 1)));
}
// Click detector: the test chord has nothing above 250 Hz, so anything left
// after three 4 kHz high-passes is a click or zipper noise.
static float clickPeak(const Buf &b, float t0, float t1) {
  const float a = 1.f - expf(-6.2831853f * 4000.f / SR);
  float z[2][3] = {}, p = 0;
  for (size_t i = 0; i < b.size() / 2; ++i)
    for (int c = 0; c < 2; ++c) {
      float x = b[2 * i + c];
      for (int k = 0; k < 3; ++k) { z[c][k] += a * (x - z[c][k]); x -= z[c][k]; }
      if (i > t0 * SR && i < t1 * SR) p = std::max(p, fabsf(x));
    }
  return p;
}
static float db(float x) { return 20.f * log10f(x + 1e-9f); }

static void writeWav(const std::string &path, const Buf &b) {
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) return;
  auto w32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
  auto w16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
  const uint32_t n = (uint32_t)b.size() * 2;
  fwrite("RIFF", 1, 4, f); w32(36 + n); fwrite("WAVEfmt ", 1, 8, f);
  w32(16); w16(1); w16(2); w32((uint32_t)SR); w32((uint32_t)SR * 4); w16(4); w16(16);
  fwrite("data", 1, 4, f); w32(n);
  for (float x : b) w16((uint16_t)(int16_t)lrintf(std::max(-1.f, std::min(1.f, x)) * 32767.f));
  fclose(f);
}

int main(int argc, char **argv) {
  if (argc < 2) return 2;
  void *lib = dlopen(argv[1], RTLD_NOW);
  if (!lib) { printf("%s\n", dlerror()); return 2; }
  g_entry = (Entry)dlsym(lib, "VSTPluginMain");
  const std::string outDir = argc > 2 ? argv[2] : "";
  g_time.tempo = 174.0;
  g_time.flags = kVstTempoValid;

  // 1) Tail after the sound stops, per mode, wet only, Decay 70 and 95.
  printf("\n1) Tail after the input stops (1 s of noise, then silence; wet level in dB)\n");
  printf("   %-9s %8s | %8s %8s | %8s %8s %8s\n", "mode", "playing", "70:+1s", "+5s", "95:+1s", "+5s", "+20s");
  for (int m = 0; m < 10; ++m) {
    float v[2][4];
    for (int d = 0; d < 2; ++d) {
      Fx fx; fx.mode(m); fx.set(Mix, 1.f); fx.set(Decay, d ? 0.95f : 0.7f); fx.resume();
      Buf in = noise(1.f, 0.3f); append(in, silence(21.f));
      Buf o = run(fx, in, 128);
      v[d][0] = rmsDb(o, 0.3f, 1.f); v[d][1] = rmsDb(o, 1.5f, 2.5f);
      v[d][2] = rmsDb(o, 5.5f, 6.5f); v[d][3] = rmsDb(o, 20.5f, 21.5f);
      CHECK(finite(o), "%s tail not finite", kNames[m]);
      CHECK(v[d][1] > -90.f, "%s: no tail 1 s after the input stopped", kNames[m]);
      CHECK(m == 9 || v[d][2] <= v[d][1] + 1.f, "%s: tail grows at Decay %d", kNames[m], d ? 95 : 70);
    }
    printf("   %-9s %8.1f | %8.1f %8.1f | %8.1f %8.1f %8.1f\n", kNames[m], v[0][0], v[0][1], v[0][2], v[1][1], v[1][2], v[1][3]);
  }

  // 2) Decay 100: full-scale noise for 10 s, then a minute of hold.
  printf("\n2) Decay 100: 10 s of full-scale noise, then 60 s of silence\n");
  printf("   %-9s %8s %10s %10s\n", "mode", "peak", "hold +2s", "hold +58s");
  for (int m = 0; m < 10; ++m) {
    for (float mod : {0.f, 1.f}) for (float tone : {0.f, 0.5f, 1.f}) {
      Fx fx; fx.mode(m); fx.set(Mix, 1.f); fx.set(Decay, 1.f); fx.set(Mod, mod); fx.set(Tone, tone); fx.resume();
      Buf in = noise(10.f, 1.f); append(in, silence(60.f));
      Buf o = run(fx, in, 256);
      const float p = peak(o), a = rmsDb(o, 11.f, 13.f), b = rmsDb(o, 67.f, 69.f), dc = dcOf(o, 60.f, 69.f);
      CHECK(finite(o) && p < 4.f, "%s runaway: peak %.2f", kNames[m], p);
      // Dub self-oscillates by design; it only has to stay bounded.
      CHECK(b < (m == 9 ? -6.f : a + 3.f), "%s grows while holding: %.1f -> %.1f dB", kNames[m], a, b);
      CHECK(dc < 0.01f, "%s DC %.4f", kNames[m], dc);
      if (mod == 0.f && tone == 0.5f) printf("   %-9s %8.2f %10.1f %10.1f\n", kNames[m], p, a, b);
    }
  }

  // 3) Clicks. A smooth low chord plays while one knob is swept, or jumps
  // end to end. Compared with the same mode when nothing moves.
  printf("\n3) Clicks: energy above 4 kHz while a knob moves (dB peak; chord itself is about -10)\n");
  printf("   %-9s %7s |%7s %7s %7s %7s %7s | %7s\n", "mode", "still", "Mix", "Decay", "Time", "Tone", "Mod", "Mode");
  const int knobs[] = {Mix, Decay, Time, Tone, Mod};
  for (int m = 0; m < 10; ++m) {
    auto test = [&](int k, int block, bool jump) {
      Fx fx; fx.mode(m); fx.set(Mix, .5f); fx.set(Decay, .7f); fx.set(Mod, .3f); fx.resume();
      Buf o = run(fx, chord(6.f, 0.3f), block, [&](float t) {
        if (k < 0 || t < 2.f) return;
        // 1 s sweeps up and down, or a jump every 0.5 s
        const float ph = fmodf(t, 2.f), tri = ph < 1.f ? ph : 2.f - ph;
        // Time bends the pitch like tape by design, and a full-range jump bends it
        // into the detector's range. So: 390 to 520 ms, swept or in one jump.
        if (k == Time) fx.set(k, .855f + .035f * (jump ? floorf(fmodf(t, 1.f) * 2.f) : tri));
        else fx.set(k, jump ? (fmodf(t, 1.f) < 0.5f ? 1.f : 0.f) : tri);
      });
      return clickPeak(o, 1.9f, 5.9f);
    };
    float worst[6] = {}, still = test(-1, 128, false);
    for (int k = 0; k < 5; ++k)
      for (int block : {32, 128, 512})
        for (bool jump : {false, true}) worst[k] = std::max(worst[k], test(knobs[k], block, jump));
    // Mode knob: from this mode to every other one.
    for (int to = 0; to < 10; ++to) {
      Fx fx; fx.mode(m); fx.set(Mix, .5f); fx.resume();
      Buf o = run(fx, chord(4.f, 0.3f), 128, [&](float t) { fx.mode(t < 2.f ? m : to); });
      worst[5] = std::max(worst[5], clickPeak(o, 1.9f, 3.9f));
    }
    printf("   %-9s %7.1f |%7.1f %7.1f %7.1f %7.1f %7.1f | %7.1f\n", kNames[m], db(still), db(worst[0]),
           db(worst[1]), db(worst[2]), db(worst[3]), db(worst[4]), db(worst[5]));
    for (int k = 0; k < 6; ++k)
      CHECK(db(worst[k]) < -56.f, "%s: click %.1f dB on knob %d", kNames[m], db(worst[k]), k);
  }

  // 4) Loudness per mode at the default knobs, and jumps on a mode change.
  printf("\n4) Wet level per mode at the default knobs (noise in at %.1f dB)\n", rmsDb(noise(1.f, .3f), 0, 1));
  float lo = 99, hi = -99;
  for (int m = 0; m < 10; ++m) {
    Fx fx; fx.mode(m); fx.set(Mix, 1.f); fx.resume();
    const float l = rmsDb(run(fx, noise(6.f, .3f), 128), 3.f, 6.f);
    printf("   %-9s %6.1f dB\n", kNames[m], l);
    lo = std::min(lo, l); hi = std::max(hi, l);
  }
  printf("   spread %.1f dB\n", hi - lo);
  CHECK(hi - lo < 9.f, "modes differ by %.1f dB", hi - lo);

  float worstJump = -99;
  for (int a = 0; a < 10; ++a) for (int b = 0; b < 10; ++b) {
    Fx fx; fx.mode(a); fx.set(Mix, 1.f); fx.set(Decay, .85f); fx.resume();
    Buf o = run(fx, noise(5.f, .3f), 128, [&](float t) { fx.mode(t < 3.f ? a : b); });
    const float before = peak(o, 2.f, 3.f), after = peak(o, 3.f, 5.f);
    // compare the change with the louder of the two modes on its own
    Fx f2; f2.mode(b); f2.set(Mix, 1.f); f2.set(Decay, .85f); f2.resume();
    const float own = peak(run(f2, noise(5.f, .3f), 128), 3.f, 5.f);
    worstJump = std::max(worstJump, db(after) - db(std::max(before, own)));
  }
  printf("   worst peak overshoot when switching mode: %+.1f dB\n", worstJump);
  CHECK(worstJump < 6.f, "mode change overshoots by %.1f dB", worstJump);

  // A ringing tail carries on through a mode change (with a short dip).
  float worstLoss = 0;
  for (int a = 0; a < 10; ++a) for (int b = 0; b < 10; ++b) {
    Buf in = noise(2.f, .3f); append(in, silence(3.f));
    Fx fx; fx.mode(a); fx.set(Mix, 1.f); fx.set(Decay, .9f); fx.resume();
    Buf o = run(fx, in, 128, [&](float t) { fx.mode(t < 2.5f ? a : b); });
    worstLoss = std::min(worstLoss, rmsDb(o, 3.f, 4.f) - rmsDb(o, 2.f, 2.5f));
  }
  printf("   ringing tail, 0.5 s after a mode change: %.1f dB at worst\n", worstLoss);
  CHECK(worstLoss > -30.f, "tail lost on a mode change (%.1f dB)", worstLoss);

  // 5) Random knob twisting with loud input at odd block sizes.
  for (int seed = 1; seed <= 6; ++seed) {
    g_rng = seed * 7919;
    Fx fx; fx.resume();
    Buf in = noise(30.f, 1.f);
    int n = 0;
    Buf o = run(fx, in, seed % 2 ? 37 : 512, [&](float) { if (++n % 7 == 0) fx.set((int)((rnd() + 1) * 2.999f), (rnd() + 1) * .5f); });
    CHECK(finite(o) && peak(o) < 4.f, "random knobs: peak %.2f", peak(o));
  }

  // 6) Restart: no old audio after stop/start; Mix 0 is bit-for-bit dry; a
  // NaN on the input must not stick.
  {
    Fx fx; fx.set(Mix, 1.f); fx.set(Decay, 1.f); fx.resume();
    run(fx, noise(2.f, 1.f), 128);
    fx.suspend(); fx.resume();
    CHECK(peak(run(fx, silence(3.f), 128)) == 0.f, "old audio after a restart");

    Fx dry; dry.set(Mix, 0.f); dry.resume();
    Buf in = noise(1.f, .5f), o = run(dry, in, 128);
    CHECK(in == o, "Mix 0 is not bit-exact dry");

    Fx bad; bad.set(Mix, .5f); bad.resume();
    Buf x = noise(1.f, .3f); x[1000] = NAN; x[2001] = INFINITY;
    CHECK(finite(run(bad, x, 128)), "NaN input leaks through");
  }

  // 7) The output must not depend on the buffer size.
  {
    Buf ref;
    for (int block : {64, 128, 256, 512}) {
      Fx fx; fx.set(Mix, .5f); fx.resume();
      g_rng = 42;
      Buf o = run(fx, noise(2.f, .3f), block);
      if (ref.empty()) ref = o;
      CHECK(o == ref, "output differs at block size %d", block);
    }
  }

  // 8) Synced time: Pong at 1/8 lands on the beat at 174 bpm.
  {
    Fx fx; fx.mode(8); fx.set(Mix, 1.f); fx.set(Mod, 0.f);
    fx.set(Time, 0.4f * (5.5f / 13.f)); fx.resume();
    CHECK(fx.text(Time) == "1/8", "expected 1/8, got %s", fx.text(Time).c_str());
    run(fx, silence(2.f), 128);  // settle on the tempo
    Buf in = silence(1.f); in[0] = in[1] = .5f;
    Buf o = run(fx, in, 128);
    size_t at = 0; float p = 0;
    // the half-time taps arrive first; look around the full time only
    for (size_t i = (size_t)(.15f * SR); i < (size_t)(.2f * SR); ++i) if (fabsf(o[2 * i]) > p) { p = fabsf(o[2 * i]); at = i; }
    printf("\n8) 1/8 at 174 bpm: echo at %.1f ms (target %.1f)\n", at / SR * 1000.f, 30000.f / 174.f);
    CHECK(fabsf(at / SR * 1000.f - 30000.f / 174.f) < 1.f, "synced echo off the beat");
  }

  // 9) Text on every knob fits the small screen.
  {
    Fx fx;
    for (int p = 0; p < 6; ++p) for (int i = 0; i <= 200; ++i) {
      fx.set(p, i / 200.f);
      CHECK(!fx.text(p).empty() && fx.text(p).size() <= 8, "text too long: %s", fx.text(p).c_str());
    }
  }

  if (!outDir.empty()) {
    // Listening clips: chord stab + noise hits, every mode at the default knobs.
    Buf in = silence(10.f);
    for (int h = 0; h < 4; ++h) for (int i = 0; i < (int)(.12f * SR); ++i) {
      const size_t at = (size_t)(h * .69f * SR) + i;
      const float env = expf(-i / (.03f * SR));
      in[2 * at] += (h % 2 ? .4f * rnd() : .4f * sinf(6.2831853f * 220.f * i / SR) + .3f * sinf(6.2831853f * 261.6f * i / SR)) * env;
      in[2 * at + 1] = in[2 * at];
    }
    for (int m = 0; m < 10; ++m) { Fx fx; fx.mode(m); fx.set(Mix, .5f); fx.resume(); writeWav(outDir + "/" + kNames[m] + ".wav", run(fx, in, 128)); }
  }

  printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
