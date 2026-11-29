// FreqFreaks — frequency-unmasking plugin suite
// Copyright (C) 2026 FreqFreaks contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// DSP quality lab: signals, measurements and WAV I/O. JUCE-free, uses only the core.
// Everything here is deterministic (own random generator), so results are reproducible.
#pragma once

#include "ff/Analyzer.h"
#include "ff/Biquad.h"
#include "ff/TrackEngine.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace lab
{

constexpr double kPi = 3.141592653589793;

using Mono = std::vector<float>;

struct Stereo
{
    Mono l, r;
    Stereo() = default;
    explicit Stereo (size_t n) : l (n, 0.0f), r (n, 0.0f) {}
    size_t size() const { return l.size(); }
};

//==============================================================================
// Deterministic random numbers (the standard distributions differ between libraries).
struct Rng
{
    std::uint64_t s;
    explicit Rng (std::uint64_t seed) : s (seed * 0x9E3779B97F4A7C15ull + 1) {}
    std::uint32_t next()   { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (std::uint32_t) (s >> 32); }
    float uniform()        { return (float) next() / 4294967296.0f; }                 // [0, 1)
    float gauss()          { float a = uniform() + 1.0e-7f, b = uniform(); return std::sqrt (-2.0f * std::log (a)) * std::cos (2.0f * (float) kPi * b); }
};

//==============================================================================
// Test signals. All return samples at the given rate; levels are peak-safe (< 1).
Mono white (double rate, double seconds, float rms, std::uint64_t seed);
Mono pink (double rate, double seconds, float rms, std::uint64_t seed);
/** Vowel-like voice: harmonic series on f0 with vibrato, three formants, syllable envelope (4 Hz). */
Mono voice (double rate, double seconds, float rms, double f0, bool syllables, std::uint64_t seed);
/** Strummed-guitar-like: band-limited saw chord through a 2-4 kHz presence bump. */
Mono guitar (double rate, double seconds, float rms, std::uint64_t seed);
/** Bass: low saw (55 Hz) with a gentle low-pass. */
Mono bass (double rate, double seconds, float rms);
/** Kick drum hits every `period` seconds: pitch-dropping sine plus a click. */
Mono kicks (double rate, double seconds, float peak, double period);
/** Snare-like hits: noise burst through a band-pass plus a 200 Hz body. */
Mono snares (double rate, double seconds, float peak, double period, std::uint64_t seed);
/** Wide pad: detuned saws, left and right decorrelated. */
Stereo pad (double rate, double seconds, float rms, std::uint64_t seed);
/** Sine with optional vibrato (cents, rate). */
Mono tone (double rate, double seconds, float amp, double hz, double vibratoCents = 0.0, double vibratoHz = 5.0);

Stereo dual (const Mono& m);                                  // the same signal left and right
Stereo panned (const Mono& m, float pan);                     // -1 left .. +1 right, constant power

//==============================================================================
// Running the engine like the plug-in does: per block, the reference's analyser sees its
// own (undelayed) input first, then the track is processed against that snapshot.
struct RunOptions
{
    double rate = 48000.0;
    int block = 256;
    ff::TrackParams params;
    bool ftz = true;                     // the plug-in runs with flush-to-zero (JUCE ScopedNoDenormals)
};

struct RunResult
{
    Stereo out;
    std::vector<ff::Budget> budgets;     // one per analysis frame
    std::vector<float> compDb;           // automatic output gain per frame
    std::vector<float> modelLossDb;      // the engine's own loudness model (lossVsInputDb) per frame
    int latency = 0;
};

RunResult run (const Stereo& track, const Stereo* reference, const RunOptions&, ff::TrackEngine* keep = nullptr);

/** Copy of the engine's filter chain (frozen at its targets), for measuring its exact response. */
ff::StereoProcessor frozenChain (const ff::TrackEngine&);

//==============================================================================
// Measurements.
double energy (const Mono&, size_t from = 0, size_t to = SIZE_MAX);
double energyDb (const Mono&, size_t from = 0, size_t to = SIZE_MAX);
Mono delayed (const Mono&, int samples);                      // shifted later, zero-filled
Mono mid (const Stereo&);
Mono side (const Stereo&);
/** Power in a band around hz (4th-order band-pass, given Q), dB. */
double bandDb (const Mono&, double rate, double hz, double q, size_t from, size_t to = SIZE_MAX);
/** Pearson correlation of L and R inside a band (band-passed first). */
double bandCorrelation (const Stereo&, double rate, double hz, double q, size_t from);
/** ITU-R BS.1770-4 K-weighted loudness, ungated, of a stereo signal (LUFS-like, dB). */
double loudnessK (const Stereo&, double rate, size_t from = 0);
/** Peak of |x[n] - 2x[n-1] + x[n-2]| — a click detector (same as the core tests). */
double peakSecondDifference (const Mono&, size_t from, size_t to);
bool allFinite (const Stereo&);

/** Complex response of a frozen chain to an impulse, for one input layout. */
struct Response
{
    std::vector<double> hz;
    std::vector<double> midDb, sideDb, monoDb;     // |Mid out| / |Mid in| for centred input, etc.
    std::vector<double> lrPhaseDiffDeg;            // phase(L) - phase(R) for a centred input
    std::vector<double> groupDelayMs;              // of the Mid path
};
Response measureChain (ff::StereoProcessor chain, double rate, const std::vector<double>& freqs);

//==============================================================================
// WAV (PCM 16 / 24 / 32-bit int, 32-bit float; mono or stereo). Returns false on failure.
bool readWav (const std::string& path, Stereo& out, double& rate);
bool writeWav (const std::string& path, const Stereo& s, double rate);

} // namespace lab
