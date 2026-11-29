// FreqFreaks — frequency-unmasking plugin suite
// Copyright (C) 2026 FreqFreaks contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "LabSupport.h"

#include <algorithm>
#include <complex>
#include <cstdio>
#include <cstring>
#include <fstream>

#if defined (__SSE__) || defined (_M_X64) || defined (__x86_64__)
 #include <xmmintrin.h>
 #define LAB_X86 1
#endif

namespace lab
{

namespace
{
    /** Flush-to-zero / denormals-are-zero for the scope, like JUCE's ScopedNoDenormals. */
    struct ScopedFtz
    {
        explicit ScopedFtz (bool on)
        {
           #if LAB_X86
            saved = _mm_getcsr();
            if (on)
                _mm_setcsr (saved | 0x8040);   // FTZ | DAZ
           #elif defined (__aarch64__)
            asm volatile ("mrs %0, fpcr" : "=r" (saved));
            if (on)
                asm volatile ("msr fpcr, %0" :: "r" (saved | (1ull << 24)));
           #else
            (void) on;
           #endif
        }
        ~ScopedFtz()
        {
           #if LAB_X86
            _mm_setcsr (saved);
           #elif defined (__aarch64__)
            asm volatile ("msr fpcr, %0" :: "r" (saved));
           #endif
        }
       #if LAB_X86
        unsigned saved = 0;
       #else
        unsigned long long saved = 0;
       #endif
    };

    void normaliseRms (Mono& x, float rms)
    {
        const double e = energy (x) / std::max<size_t> (1, x.size());
        const float g = e > 0.0 ? rms / (float) std::sqrt (e) : 0.0f;
        for (auto& v : x)
            v *= g;
    }

    /** One-pole low-pass, in place. */
    void lowpass (Mono& x, double rate, double hz)
    {
        const float a = (float) std::exp (-2.0 * kPi * hz / rate);
        float y = 0.0f;
        for (auto& v : x)
            v = y = (1.0f - a) * v + a * y;
    }

    void biquadInPlace (Mono& x, const ff::BiquadCoeffs& c)
    {
        ff::BiquadState s;
        for (auto& v : x)
            v = s.process (v, c);
    }

    /** Band-limited saw by additive synthesis (harmonics below 0.45 rate). */
    void addSaw (Mono& x, double rate, double hz, float amp, double phase0, double detuneCents = 0.0)
    {
        const double f = hz * std::pow (2.0, detuneCents / 1200.0);
        const int harmonics = std::max (1, (int) (rate * 0.45 / f));
        for (int h = 1; h <= harmonics && h <= 60; ++h)
        {
            const double w = 2.0 * kPi * f * h / rate;
            const float a = amp / (float) h;
            for (size_t i = 0; i < x.size(); ++i)
                x[i] += a * (float) std::sin (w * (double) i + phase0 * h);
        }
    }
}

//==============================================================================
Mono white (double rate, double seconds, float rms, std::uint64_t seed)
{
    Rng r (seed);
    Mono x ((size_t) (rate * seconds));
    for (auto& v : x)
        v = r.gauss();
    normaliseRms (x, rms);
    return x;
}

Mono pink (double rate, double seconds, float rms, std::uint64_t seed)
{
    // Paul Kellet's filter on white noise.
    Rng r (seed);
    Mono x ((size_t) (rate * seconds));
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (auto& v : x)
    {
        const double w = r.gauss();
        b0 = 0.99886 * b0 + w * 0.0555179;  b1 = 0.99332 * b1 + w * 0.0750759;
        b2 = 0.96900 * b2 + w * 0.1538520;  b3 = 0.86650 * b3 + w * 0.3104856;
        b4 = 0.55000 * b4 + w * 0.5329522;  b5 = -0.7616 * b5 - w * 0.0168980;
        v = (float) (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362);
        b6 = w * 0.115926;
    }
    normaliseRms (x, rms);
    return x;
}

Mono voice (double rate, double seconds, float rms, double f0, bool syllables, std::uint64_t seed)
{
    Rng r (seed);
    const size_t n = (size_t) (rate * seconds);
    Mono x (n, 0.0f);
    // Glottal source: harmonics with -12 dB/oct roll-off, 5.5 Hz vibrato of 30 cents.
    double phase = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double f = f0 * std::pow (2.0, 30.0 / 1200.0 * std::sin (2.0 * kPi * 5.5 * (double) i / rate));
        phase += 2.0 * kPi * f / rate;
        float s = 0.0f;
        for (int h = 1; h * f < rate * 0.45 && h <= 40; ++h)
            s += (float) (std::sin (phase * h) / (h * h * 0.5 + 0.5));
        x[i] = s + 0.02f * r.gauss();   // a little breath
    }
    // Formants of an "a" (730, 1090, 2440 Hz) as parallel band-passes.
    Mono out (n, 0.0f);
    const double formants[][2] = { { 730.0, 6.0 }, { 1090.0, 8.0 }, { 2440.0, 10.0 } };
    const float gains[] = { 1.0f, 0.6f, 0.35f };
    for (int k = 0; k < 3; ++k)
    {
        Mono band = x;
        biquadInPlace (band, ff::BiquadCoeffs::bandpass (rate, formants[k][0], formants[k][1]));
        for (size_t i = 0; i < n; ++i)
            out[i] += gains[k] * band[i];
    }
    if (syllables)
    {
        // 4 syllables per second: 180 ms on, smooth edges, then a short gap.
        for (size_t i = 0; i < n; ++i)
        {
            const double t = std::fmod ((double) i / rate, 0.25);
            const double env = t < 0.02 ? t / 0.02 : (t < 0.18 ? 1.0 : (t < 0.22 ? 1.0 - (t - 0.18) / 0.04 : 0.0));
            out[i] *= (float) env;
        }
    }
    normaliseRms (out, rms);
    return out;
}

Mono guitar (double rate, double seconds, float rms, std::uint64_t seed)
{
    const size_t n = (size_t) (rate * seconds);
    Mono x (n, 0.0f);
    const double chord[] = { 196.0, 246.94, 293.66, 392.0 };   // G major
    Rng r (seed);
    for (double hz : chord)
        addSaw (x, rate, hz, 0.25f, r.uniform() * 6.28, (r.uniform() - 0.5) * 8.0);
    // Strums every 0.5 s with a decay, presence bump at 3 kHz.
    for (size_t i = 0; i < n; ++i)
    {
        const double t = std::fmod ((double) i / rate, 0.5);
        x[i] *= (float) (0.35 + 0.65 * std::exp (-t * 6.0));
    }
    biquadInPlace (x, ff::BiquadCoeffs::peaking (rate, 3000.0, 1.0, 6.0));
    lowpass (x, rate, 7000.0);
    normaliseRms (x, rms);
    return x;
}

Mono bass (double rate, double seconds, float rms)
{
    Mono x ((size_t) (rate * seconds), 0.0f);
    addSaw (x, rate, 55.0, 1.0f, 0.0);
    lowpass (x, rate, 400.0);
    normaliseRms (x, rms);
    return x;
}

Mono kicks (double rate, double seconds, float peak, double period)
{
    Mono x ((size_t) (rate * seconds), 0.0f);
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = std::fmod ((double) i / rate, period);
        // Pitch falls from 140 to 50 Hz; the phase is the integral of that.
        const double phase = 2.0 * kPi * (50.0 * t + 90.0 / 30.0 * (1.0 - std::exp (-t * 30.0)));
        const double body = std::sin (phase) * std::exp (-t * 7.0);
        const double click = t < 0.002 ? (1.0 - t / 0.002) * 0.5 : 0.0;
        x[i] = (float) (peak * (0.85 * body + click));
    }
    return x;
}

Mono snares (double rate, double seconds, float peak, double period, std::uint64_t seed)
{
    Rng r (seed);
    Mono noise ((size_t) (rate * seconds));
    for (auto& v : noise)
        v = r.gauss();
    biquadInPlace (noise, ff::BiquadCoeffs::bandpass (rate, 3500.0, 0.7));
    Mono x (noise.size(), 0.0f);
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = std::fmod ((double) i / rate, period);
        x[i] = (float) (peak * (0.5 * noise[i] * std::exp (-t * 25.0) + 0.6 * std::sin (2.0 * kPi * 200.0 * t) * std::exp (-t * 35.0)));
    }
    return x;
}

Stereo pad (double rate, double seconds, float rms, std::uint64_t seed)
{
    const size_t n = (size_t) (rate * seconds);
    Stereo s (n);
    Rng r (seed);
    const double notes[] = { 220.0, 277.18, 329.63, 440.0 };
    for (double hz : notes)
    {
        addSaw (s.l, rate, hz, 0.2f, r.uniform() * 6.28, -7.0);
        addSaw (s.r, rate, hz, 0.2f, r.uniform() * 6.28, +7.0);
    }
    lowpass (s.l, rate, 2500.0);
    lowpass (s.r, rate, 2500.0);
    normaliseRms (s.l, rms);
    normaliseRms (s.r, rms);
    return s;
}

Mono tone (double rate, double seconds, float amp, double hz, double vibratoCents, double vibratoHz)
{
    Mono x ((size_t) (rate * seconds));
    double phase = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double f = hz * std::pow (2.0, vibratoCents / 1200.0 * std::sin (2.0 * kPi * vibratoHz * (double) i / rate));
        phase += 2.0 * kPi * f / rate;
        x[i] = amp * (float) std::sin (phase);
    }
    return x;
}

Stereo dual (const Mono& m)
{
    Stereo s;
    s.l = m;
    s.r = m;
    return s;
}

Stereo panned (const Mono& m, float pan)
{
    const float a = (pan + 1.0f) * 0.25f * (float) kPi;
    Stereo s (m.size());
    for (size_t i = 0; i < m.size(); ++i)
    {
        s.l[i] = m[i] * std::cos (a) * 1.41421356f;
        s.r[i] = m[i] * std::sin (a) * 1.41421356f;
    }
    return s;
}

//==============================================================================
RunResult run (const Stereo& track, const Stereo* reference, const RunOptions& o, ff::TrackEngine* keep)
{
    ScopedFtz ftz (o.ftz);
    ff::TrackEngine local;
    auto& e = keep != nullptr ? *keep : local;
    e.prepare (o.rate, o.block);

    ff::Analyzer refAnalyzer;
    refAnalyzer.prepare (o.rate);

    RunResult res;
    res.out = track;
    res.latency = e.latencySamples();
    const size_t n = track.size();
    std::vector<float> refL ((size_t) o.block), refR ((size_t) o.block);

    for (size_t pos = 0; pos < n; pos += (size_t) o.block)
    {
        const int len = (int) std::min<size_t> ((size_t) o.block, n - pos);
        ff::ReferenceSnapshot snap;
        if (reference != nullptr)
        {
            for (int i = 0; i < len; ++i)
            {
                refL[(size_t) i] = pos + (size_t) i < reference->size() ? reference->l[pos + (size_t) i] : 0.0f;
                refR[(size_t) i] = pos + (size_t) i < reference->size() ? reference->r[pos + (size_t) i] : 0.0f;
            }
            refAnalyzer.process (refL.data(), refR.data(), len);
            snap.valid = true;
            snap.midDb = refAnalyzer.midDb();
            snap.hasFine = true;
            snap.fineMidDb = refAnalyzer.fineMidDb();
        }
        e.process (res.out.l.data() + pos, res.out.r.data() + pos, len, o.params, snap);
        res.budgets.push_back (e.budget());
        res.compDb.push_back (e.compensationDb());
        res.modelLossDb.push_back (e.loudnessChangeDb());
    }
    return res;
}

ff::StereoProcessor frozenChain (const ff::TrackEngine& e)
{
    ff::StereoProcessor chain = e.processor();
    chain.snapToTargets();
    // Flush whatever audio is still ringing in the filters and decorrelators.
    std::vector<float> zl (4096, 0.0f), zr (4096, 0.0f);
    for (int i = 0; i < 24; ++i)
        chain.process (zl.data(), zr.data(), 4096);
    return chain;
}

//==============================================================================
double energy (const Mono& x, size_t from, size_t to)
{
    double e = 0.0;
    to = std::min (to, x.size());
    for (size_t i = from; i < to; ++i)
        e += (double) x[i] * x[i];
    return e;
}

double energyDb (const Mono& x, size_t from, size_t to)
{
    return 10.0 * std::log10 (energy (x, from, to) + 1.0e-30);
}

Mono delayed (const Mono& x, int samples)
{
    Mono y (x.size(), 0.0f);
    for (size_t i = (size_t) std::max (0, samples); i < x.size(); ++i)
        y[i] = x[i - (size_t) samples];
    return y;
}

Mono mid (const Stereo& s)
{
    Mono m (s.size());
    for (size_t i = 0; i < m.size(); ++i)
        m[i] = 0.5f * (s.l[i] + s.r[i]);
    return m;
}

Mono side (const Stereo& s)
{
    Mono m (s.size());
    for (size_t i = 0; i < m.size(); ++i)
        m[i] = 0.5f * (s.l[i] - s.r[i]);
    return m;
}

double bandDb (const Mono& x, double rate, double hz, double q, size_t from, size_t to)
{
    const auto c = ff::BiquadCoeffs::bandpass (rate, hz, q);
    ff::BiquadState a, b;
    double e = 0.0;
    to = std::min (to, x.size());
    for (size_t i = 0; i < to; ++i)
    {
        const float y = b.process (a.process (x[i], c), c);
        if (i >= from)
            e += (double) y * y;
    }
    return 10.0 * std::log10 (e + 1.0e-30);
}

double bandCorrelation (const Stereo& s, double rate, double hz, double q, size_t from)
{
    const auto c = ff::BiquadCoeffs::bandpass (rate, hz, q);
    ff::BiquadState l1, l2, r1, r2;
    double ll = 0, rr = 0, lr = 0;
    for (size_t i = 0; i < s.size(); ++i)
    {
        const double l = l2.process (l1.process (s.l[i], c), c);
        const double r = r2.process (r1.process (s.r[i], c), c);
        if (i >= from)
            ll += l * l, rr += r * r, lr += l * r;
    }
    return lr / std::sqrt (ll * rr + 1.0e-30);
}

double loudnessK (const Stereo& s, double rate, size_t from)
{
    // BS.1770-4 K-weighting: high shelf (+4 dB above ~1.5 kHz) then RLB high-pass at 38 Hz,
    // designed for any rate from the analogue parameters (as pyloudnorm does).
    auto shelf = [&] {
        const double G = 3.999843853973347, Q = 0.7071752369554196, fc = 1681.974450955533;
        const double K = std::tan (kPi * fc / rate), Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        ff::BiquadCoeffs c;
        c.b0 = (float) ((Vh + Vb * K / Q + K * K) / a0);
        c.b1 = (float) (2.0 * (K * K - Vh) / a0);
        c.b2 = (float) ((Vh - Vb * K / Q + K * K) / a0);
        c.a1 = (float) (2.0 * (K * K - 1.0) / a0);
        c.a2 = (float) ((1.0 - K / Q + K * K) / a0);
        return c;
    }();
    auto highpass = [&] {
        const double Q = 0.5003270373238773, fc = 38.13547087602444;
        const double K = std::tan (kPi * fc / rate);
        const double a0 = 1.0 + K / Q + K * K;
        ff::BiquadCoeffs c;
        c.b0 = (float) (1.0 / a0);
        c.b1 = (float) (-2.0 / a0);
        c.b2 = (float) (1.0 / a0);
        c.a1 = (float) (2.0 * (K * K - 1.0) / a0);
        c.a2 = (float) ((1.0 - K / Q + K * K) / a0);
        return c;
    }();
    double sum = 0.0;
    for (const Mono* ch : { &s.l, &s.r })
    {
        ff::BiquadState a, b;
        for (size_t i = 0; i < ch->size(); ++i)
        {
            const double y = b.process (a.process ((*ch)[i], shelf), highpass);
            if (i >= from)
                sum += y * y;
        }
    }
    const double mean = sum / (double) std::max<size_t> (1, s.size() - from);
    return -0.691 + 10.0 * std::log10 (mean + 1.0e-30);
}

double peakSecondDifference (const Mono& x, size_t from, size_t to)
{
    double m = 0.0;
    to = std::min (to, x.size());
    for (size_t i = std::max<size_t> (from, 2); i < to; ++i)
        m = std::max (m, (double) std::abs (x[i] - 2.0f * x[i - 1] + x[i - 2]));
    return m;
}

bool allFinite (const Stereo& s)
{
    for (size_t i = 0; i < s.size(); ++i)
        if (! std::isfinite (s.l[i]) || ! std::isfinite (s.r[i]))
            return false;
    return true;
}

Response measureChain (ff::StereoProcessor chain, double rate, const std::vector<double>& freqs)
{
    const size_t n = 1u << 16;
    Stereo imp (n);
    imp.l[0] = imp.r[0] = 1.0f;                               // centred impulse (Mid = 1, Side = 0)
    for (size_t pos = 0; pos < n; pos += 512)
        chain.process (imp.l.data() + pos, imp.r.data() + pos, 512);
    const auto m = mid (imp), s = side (imp);

    auto dft = [&] (const Mono& x, double hz) {
        std::complex<double> acc {};
        const double w = -2.0 * kPi * hz / rate;
        for (size_t i = 0; i < x.size(); ++i)
            acc += (double) x[i] * std::polar (1.0, w * (double) i);
        return acc;
    };

    Response r;
    for (double hz : freqs)
    {
        const auto hm = dft (m, hz), hs = dft (s, hz), hl = dft (imp.l, hz), hr = dft (imp.r, hz);
        r.hz.push_back (hz);
        r.midDb.push_back (20.0 * std::log10 (std::abs (hm) + 1e-12));
        r.sideDb.push_back (20.0 * std::log10 (std::abs (hs) + 1e-12));
        r.monoDb.push_back (20.0 * std::log10 (std::abs (hm) + 1e-12));   // mono fold-down hears the Mid only
        double diff = std::arg (hl) - std::arg (hr);
        while (diff > kPi) diff -= 2 * kPi;
        while (diff < -kPi) diff += 2 * kPi;
        r.lrPhaseDiffDeg.push_back (diff * 180.0 / kPi);
        // Group delay of the Mid path from the phase slope.
        const double dh = hz * 0.01;
        const auto h1 = dft (m, hz - dh), h2 = dft (m, hz + dh);
        double dphi = std::arg (h2) - std::arg (h1);
        while (dphi > kPi) dphi -= 2 * kPi;
        while (dphi < -kPi) dphi += 2 * kPi;
        r.groupDelayMs.push_back (-dphi / (2.0 * kPi * 2.0 * dh) * 1000.0);
    }
    return r;
}

//==============================================================================
namespace
{
    template <typename T> void put (std::ofstream& f, T v) { f.write (reinterpret_cast<const char*> (&v), sizeof (T)); }
}

bool readWav (const std::string& path, Stereo& out, double& rate)
{
    std::ifstream f (path, std::ios::binary);
    if (! f)
        return false;
    std::vector<char> data ((std::istreambuf_iterator<char> (f)), std::istreambuf_iterator<char>());
    if (data.size() < 44 || std::memcmp (data.data(), "RIFF", 4) != 0 || std::memcmp (data.data() + 8, "WAVE", 4) != 0)
        return false;
    int format = 0, channels = 0, bits = 0;
    const char* samples = nullptr;
    size_t bytes = 0;
    for (size_t pos = 12; pos + 8 <= data.size();)
    {
        std::uint32_t size;
        std::memcpy (&size, data.data() + pos + 4, 4);
        const char* body = data.data() + pos + 8;
        if (std::memcmp (data.data() + pos, "fmt ", 4) == 0)
        {
            std::uint16_t fmt, ch, bps;
            std::uint32_t sr;
            std::memcpy (&fmt, body, 2); std::memcpy (&ch, body + 2, 2); std::memcpy (&sr, body + 4, 4); std::memcpy (&bps, body + 14, 2);
            if (fmt == 0xFFFE && size >= 26)
                std::memcpy (&fmt, body + 24, 2);   // WAVE_FORMAT_EXTENSIBLE: sub-format
            format = fmt; channels = ch; rate = sr; bits = bps;
        }
        else if (std::memcmp (data.data() + pos, "data", 4) == 0)
        {
            samples = body;
            bytes = std::min<size_t> (size, data.size() - (pos + 8));
        }
        pos += 8 + size + (size & 1);
    }
    if (samples == nullptr || channels < 1 || (format != 1 && format != 3))
        return false;
    const int bps = bits / 8;
    const size_t frames = bytes / (size_t) (bps * channels);
    out = Stereo (frames);
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < std::min (channels, 2); ++c)
        {
            const char* p = samples + (i * (size_t) channels + (size_t) c) * (size_t) bps;
            float v = 0.0f;
            if (format == 3 && bits == 32) { std::memcpy (&v, p, 4); }
            else if (bits == 16) { std::int16_t s; std::memcpy (&s, p, 2); v = s / 32768.0f; }
            else if (bits == 24) { std::int32_t s = (std::int32_t) (((std::uint32_t) (std::uint8_t) p[0] << 8) | ((std::uint32_t) (std::uint8_t) p[1] << 16) | ((std::uint32_t) (std::uint8_t) p[2] << 24)); v = (float) (s / 2147483648.0); }
            else if (bits == 32) { std::int32_t s; std::memcpy (&s, p, 4); v = (float) (s / 2147483648.0); }
            (c == 0 ? out.l : out.r)[i] = v;
        }
    if (channels == 1)
        out.r = out.l;
    return true;
}

bool writeWav (const std::string& path, const Stereo& s, double rate)
{
    std::ofstream f (path, std::ios::binary);
    if (! f)
        return false;
    const std::uint32_t frames = (std::uint32_t) s.size(), dataBytes = frames * 8;
    f.write ("RIFF", 4); put<std::uint32_t> (f, 36 + dataBytes); f.write ("WAVE", 4);
    f.write ("fmt ", 4); put<std::uint32_t> (f, 16); put<std::uint16_t> (f, 3); put<std::uint16_t> (f, 2);
    put<std::uint32_t> (f, (std::uint32_t) rate); put<std::uint32_t> (f, (std::uint32_t) rate * 8); put<std::uint16_t> (f, 8); put<std::uint16_t> (f, 32);
    f.write ("data", 4); put<std::uint32_t> (f, dataBytes);
    for (size_t i = 0; i < s.size(); ++i)
    {
        put<float> (f, s.l[i]);
        put<float> (f, s.r[i]);
    }
    return (bool) f;
}

} // namespace lab
