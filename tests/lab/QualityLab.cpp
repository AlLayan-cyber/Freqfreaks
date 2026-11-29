// FreqFreaks — frequency-unmasking plugin suite
// Copyright (C) 2026 FreqFreaks contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// DSP quality lab. Measures the real DSP core (no mock-ups) on reproducible synthetic
// scenarios, or on your own stems, and writes a Markdown report.
//
//   freqfreaks_lab report <report.md> [--quick]
//       All suites on synthetic signals. Exit code 1 if a hard check fails
//       (latency, finite output, stability); the other numbers are measurements.
//
//   freqfreaks_lab stems <track.wav> <reference.wav> <out-dir> [--amount 0.7] [--space 1] [--sharp 0]
//       Your own audio: the track yields to the reference. Writes processed.wav, delta.wav
//       and report.md (levels, loudness, mono, correlation, stability).
//
//   freqfreaks_lab compare <dry.wav> <processed.wav> <reference.wav> <out-dir>
//       A render from any plug-in (FreqFreaks, Trackspacer, ...) against its dry source: the
//       render's latency is found by cross-correlation, then the same report is written.
//
// Objective measurements only. Whether something sounds better is a listening question;
// the report says so where it matters.

#include "LabSupport.h"

#include <algorithm>
#include <chrono>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <sstream>
#include <string>

using namespace lab;

namespace
{
std::ostringstream md;          // the report
int hardFailures = 0, knownIssues = 0;
bool quick = false;

/** A real problem that is documented in docs/research and not fixed yet: reported, but it
    does not fail the build. When it is fixed, turn it into hard(). */
void known (bool ok, const std::string& what)
{
    md << (ok ? "- PASS — " : "- **ИЗВЕСТНАЯ ПРОБЛЕМА** — ") << what << "\n";
    if (! ok)
        ++knownIssues;
    std::printf ("%s %s\n", ok ? "[pass]" : "[KNOWN]", what.c_str());
}

void hard (bool ok, const std::string& what)
{
    md << (ok ? "- PASS — " : "- **FAIL** — ") << what << "\n";
    if (! ok)
        ++hardFailures;
    std::printf ("%s %s\n", ok ? "[pass]" : "[FAIL]", what.c_str());
}

std::string f1 (double v)  { char b[32]; std::snprintf (b, sizeof b, "%.1f", v); return b; }
std::string f2 (double v)  { char b[32]; std::snprintf (b, sizeof b, "%.2f", v); return b; }
std::string f3 (double v)  { char b[32]; std::snprintf (b, sizeof b, "%.3f", v); return b; }
std::string sci (double v) { char b[32]; std::snprintf (b, sizeof b, "%.1e", v); return b; }

ff::TrackParams defaults()
{
    ff::TrackParams p;          // the plug-in's defaults
    p.amount = 0.7f;
    p.spaceAmount = 1.0f;
    p.speed = 0.3f;
    return p;
}

/** A scenario: a track that yields, its reference, and the frequency where they clash. */
struct Scenario
{
    std::string name;
    Stereo track, reference;
    double clashHz;
};

Scenario guitarVsVoice (double rate, double seconds)
{
    return { "гитара (моно в центре) → вокал", dual (guitar (rate, seconds, 0.12f, 11)), dual (voice (rate, seconds, 0.08f, 220.0, true, 12)), 2500.0 };
}
Scenario padVsVoice (double rate, double seconds)
{
    return { "пэд (широкий) → вокал", pad (rate, seconds, 0.08f, 21), dual (voice (rate, seconds, 0.08f, 196.0, true, 22)), 1000.0 };
}
Scenario bassVsKick (double rate, double seconds)
{
    return { "бас → бочка", dual (bass (rate, seconds, 0.15f)), dual (kicks (rate, seconds, 0.7f, 0.5)), 60.0 };
}
Scenario snareVsVoice (double rate, double seconds)
{
    return { "малый → вокал", dual (snares (rate, seconds, 0.6f, 0.5, 31)), dual (voice (rate, seconds, 0.08f, 220.0, true, 32)), 2500.0 };
}

size_t steadyFrom (double rate)   { return (size_t) (rate * 2.0); }

//==============================================================================
void suiteLatency()
{
    md << "\n## 1. Задержка (latency)\n\nИмпульс через движок; позиция пика на выходе должна быть ровно равна заявленной задержке.\n\n";
    md << "| Частота | Блок | Заявлено | Измерено |\n|---|---|---|---|\n";
    bool ok = true;
    for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 })
        for (int block : { 1, 7, 64, 333, 4096 })
        {
            if (quick && (block == 1 || rate > 100000.0))
                continue;
            Stereo x ((size_t) (rate * 0.5));
            const size_t at = 1000;
            x.l[at] = x.r[at] = 0.5f;
            RunOptions o;
            o.rate = rate;
            o.block = block;
            o.params = defaults();
            const auto r = run (x, nullptr, o);
            size_t peak = 0;
            for (size_t i = 0; i < r.out.size(); ++i)
                if (std::abs (r.out.l[i]) > std::abs (r.out.l[peak]))
                    peak = i;
            const int measured = (int) peak - (int) at;
            ok = ok && measured == r.latency && std::abs (r.out.l[peak] - 0.5f) < 1.0e-6f;
            if (block == 64 || block == 333)
                md << "| " << rate / 1000.0 << " кГц | " << block << " | " << r.latency << " | " << measured << " |\n";
        }
    md << "\n";
    hard (ok, "задержка равна заявленной на всех частотах и размерах блока (1–4096), импульс проходит без изменения");
}

//==============================================================================
void suiteBlockInvariance()
{
    md << "\n## 2. Зависимость от размера буфера\n\n";
    const double rate = 48000.0;

    // (a) The track's own engine: a stationary reference, the track itself starts and stops.
    // The reference's analysis does not change, so only the engine's own timing is measured.
    md << "**(а) Собственный движок трека.** Референс неподвижен (шум в полосе 2 кГц), трек — розовый шум, 300 мс звучит / 700 мс "
          "тишина. Время, за которое трек освобождает 50% глубины после своего начала, и возврат после конца; Duck. Должно не зависеть от буфера.\n\n";
    md << "| Буфер | Освобождение до 50% | Возврат до 50% |\n|---|---|---|\n";
    const double seconds = quick ? 5.0 : 9.0;
    auto refNoise = pink (rate, seconds, 0.08f, 71);
    {
        ff::BiquadState a, b;
        const auto c = ff::BiquadCoeffs::bandpass (rate, 2000.0, 1.0);
        for (auto& v : refNoise)
            v = b.process (a.process (v, c), c);
    }
    const auto refStill = dual (refNoise);
    auto gated = pink (rate, seconds, 0.12f, 72);
    for (size_t i = 0; i < gated.size(); ++i)
    {
        const double ph = std::fmod ((double) i / rate, 1.0);
        gated[i] *= (float) (ph < 0.3 ? std::min (1.0, ph / 0.002) : std::max (0.0, 1.0 - (ph - 0.3) / 0.002));
    }
    const auto trackGated = dual (gated);
    double spread50 = 0.0, spreadRel = 0.0, first50 = 0.0, firstRel = 0.0;
    bool firstCase = true;
    for (int block : { 256, 1024, 2048 })
    {
        RunOptions o;
        o.rate = rate;
        o.block = block;
        o.params = defaults();
        o.params.speed = 1.0f;
        o.params.spaceAmount = 0.0f;
        const auto r = run (trackGated, &refStill, o);
        const auto in = delayed (mid (trackGated), r.latency), out = mid (r.out);
        const size_t step = (size_t) (0.002 * rate);
        const int steps = 500;
        std::vector<double> att (steps, 0.0);
        int periods = 0;
        for (double p0 = 2.0; p0 + 1.0 <= seconds; p0 += 1.0, ++periods)
            for (int k = 0; k < steps; ++k)
            {
                const size_t a = (size_t) (p0 * rate) + (size_t) r.latency + (size_t) k * step;
                att[(size_t) k] += bandDb (in, rate, 2000.0, 4.0, a, a + step * 2) - bandDb (out, rate, 2000.0, 4.0, a, a + step * 2);
            }
        double depth = 0.0;
        for (int k = 100; k < 145; ++k)
            depth = std::max (depth, att[(size_t) k] / periods);
        int t50 = -1, r50 = -1;
        for (int k = 0; k < 145 && t50 < 0; ++k)
            if (att[(size_t) k] / periods >= 0.5 * depth) t50 = k;
        for (int k = 152; k < steps && r50 < 0; ++k)
            if (att[(size_t) k] / periods <= 0.5 * depth) r50 = k;
        const double tMs = t50 * 2.0, rMs = r50 < 0 ? 700.0 : r50 * 2.0 - 300.0;
        if (firstCase)
            first50 = tMs, firstRel = rMs, firstCase = false;
        spread50 = std::max (spread50, std::abs (tMs - first50));
        spreadRel = std::max (spreadRel, std::abs (rMs - firstRel));
        md << "| " << block << " | " << f1 (tMs) << " мс | " << f1 (rMs) << " мс после конца |\n";
    }
    md << "\n";
    hard (spread50 <= 6.0 && spreadRel <= 12.0, "время реакции движка трека не зависит от буфера (256 / 1024 / 2048, допуск ±6 / ±12 мс)");

    // (b) The whole picture with a moving reference: the reference's analysis reaches the track
    // once per block, so a bigger block brings it in earlier or later (see the audit, 4.2).
    md << "\n**(б) С подвижным референсом** (гитара → вокал). Анализ референса передаётся треку раз за блок, поэтому при большом буфере "
          "он приходит «крупнее» — это отдельная причина (аудит, раздел 4.2).\n\n";
    const auto sc = guitarVsVoice (rate, quick ? 4.0 : 8.0);
    RunOptions o;
    o.rate = rate;
    o.params = defaults();
    o.block = 512;
    const auto ref = run (sc.track, &sc.reference, o);
    md << "| Блок | Разница с блоком 512 (уровень разностного сигнала) |\n|---|---|\n";
    double worst = -200.0;
    for (int block : { 32, 64, 128, 1000, 2048 })
    {
        o.block = block;
        const auto r = run (sc.track, &sc.reference, o);
        Mono diff (r.out.size());
        for (size_t i = 0; i < diff.size(); ++i)
            diff[i] = r.out.l[i] - ref.out.l[i];
        const double db = energyDb (diff, steadyFrom (rate)) - energyDb (ref.out.l, steadyFrom (rate));
        worst = std::max (worst, db);
        md << "| " << block << " | " << f1 (db) << " дБ относительно сигнала |\n";
    }
    md << "\n";
    known (worst < -40.0, "разница между размерами буфера с подвижным референсом ниже −40 дБ; анализ референса приходит раз за блок "
                          "(аудит, раздел 4.2)");
}

//==============================================================================
std::vector<double> bandCentres (double lo, double hi)
{
    std::vector<double> f;
    const auto& layout = ff::BandLayout::get();
    for (int b = 0; b < ff::kNumBands; ++b)
        if (layout.centreHz[(size_t) b] >= lo && layout.centreHz[(size_t) b] <= hi)
            f.push_back (layout.centreHz[(size_t) b]);
    return f;
}

void suiteResponse()
{
    md << "\n## 3. Частотная и фазовая характеристика, точность подавления\n\n"
          "После 6 с сценария цепочка фильтров «замораживается», и её точная характеристика снимается импульсом. "
          "Цель = то, что бюджет поручил вырезать из Mid (Space + EQ) в каждой полосе; результат = реальное ослабление Mid.\n\n";
    const double rate = 48000.0;
    const auto sc = guitarVsVoice (rate, 6.0);
    md << "| Sharp | Ср. ошибка | Макс. ошибка | Утечка ниже Range (30–50 Гц) | Мах. раздвижка L/R по фазе | Групповая задержка 100 Гц / 1 кГц / 5 кГц |\n|---|---|---|---|---|---|\n";
    for (float sharp : { 0.0f, 0.45f, 1.0f })
    {
        RunOptions o;
        o.rate = rate;
        o.params = defaults();
        o.params.sharp = sharp;
        o.params.sharpStep = ff::sharpStepFor (sharp);
        ff::TrackEngine e;
        const auto r = run (sc.track, &sc.reference, o, &e);
        const auto& budget = e.budget();
        const auto freqs = bandCentres (60.0, 14000.0);
        const auto resp = measureChain (frozenChain (e), rate, freqs);
        const auto& layout = ff::BandLayout::get();
        double sumErr = 0.0, maxErr = 0.0;
        int nErr = 0;
        for (size_t k = 0; k < freqs.size(); ++k)
        {
            const int b = layout.bandForHz ((float) freqs[k]);
            const double target = budget.space[(size_t) b] + budget.eq[(size_t) b];
            const double got = -resp.midDb[k];
            if (target < 0.3 && got < 0.3)
                continue;
            const double err = got - target;
            sumErr += std::abs (err);
            maxErr = std::max (maxErr, std::abs (err));
            ++nErr;
        }
        const auto low = measureChain (frozenChain (e), rate, { 30.0, 40.0, 50.0 });
        double leak = 0.0;
        for (double v : low.midDb)
            leak = std::max (leak, -v);
        double phase = 0.0;
        for (double v : resp.lrPhaseDiffDeg)
            phase = std::max (phase, std::abs (v));
        const auto gd = measureChain (frozenChain (e), rate, { 100.0, 1000.0, 5000.0 });
        md << "| " << (int) (sharp * 100) << "% | " << f2 (nErr ? sumErr / nErr : 0.0) << " дБ | " << f2 (maxErr) << " дБ | " << f2 (leak)
           << " дБ | " << f1 (phase) << "° | " << f2 (gd.groupDelayMs[0]) << " / " << f2 (gd.groupDelayMs[1]) << " / " << f2 (gd.groupDelayMs[2]) << " мс |\n";
    }
    md << "\nОшибка считается только там, где что-то режется (цель или результат > 0,3 дБ). Разница фаз L/R — это и есть работа Space "
          "(часть Mid уходит в Side); в моно её не слышно (см. раздел 5).\n";
}

//==============================================================================
void suiteLoudness()
{
    md << "\n## 4. Громкость и энергия\n\nK-взвешенная громкость (BS.1770, без гейта) выхода против входа на установившемся участке; "
          "«модель» — оценка, по которой плагин считает компенсацию.\n\n";
    md << "| Сценарий | Режим | Энергия L+R | Громкость K | Модель плагина | Смещение модели |\n|---|---|---|---|---|---|\n";
    const double rate = 48000.0;
    for (auto make : { guitarVsVoice, padVsVoice, bassVsKick })
    {
        const auto sc = make (rate, quick ? 5.0 : 8.0);
        for (int mode = 0; mode < 3; ++mode)
        {
            RunOptions o;
            o.rate = rate;
            o.params = defaults();
            o.params.spaceComp = mode == 1;
            o.params.autoGain = mode == 2;
            const auto r = run (sc.track, &sc.reference, o);
            Stereo in;
            in.l = delayed (sc.track.l, r.latency);
            in.r = delayed (sc.track.r, r.latency);
            const size_t from = steadyFrom (rate);
            const double eIn = energy (in.l, from) + energy (in.r, from), eOut = energy (r.out.l, from) + energy (r.out.r, from);
            const double dE = 10.0 * std::log10 (eOut / eIn);
            const double dL = loudnessK (r.out, rate, from) - loudnessK (in, rate, from);
            double model = 0.0, comp = 0.0;
            for (size_t i = r.modelLossDb.size() / 2; i < r.modelLossDb.size(); ++i)
                model += r.modelLossDb[i], comp += r.compDb[i];
            model /= (double) (r.modelLossDb.size() - r.modelLossDb.size() / 2);
            comp /= (double) (r.compDb.size() - r.compDb.size() / 2);
            const double predicted = model + comp;   // the model's change plus the gain it applied
            const char* names[] = { "без компенсации", "Space comp", "Auto" };
            md << "| " << sc.name << " | " << names[mode] << " | " << f2 (dE) << " дБ | " << f2 (dL) << " дБ | " << f2 (predicted)
               << " дБ | " << f2 (dL - predicted) << " дБ |\n";
        }
    }
    md << "\nAuto должен давать громкость ≈ 0 дБ. Смещение = измерено − модель: насколько оценка плагина расходится со стандартным измерителем.\n";
}

//==============================================================================
void suiteStereo()
{
    md << "\n## 5. Стерео, корреляция и моно\n\nКорреляция L/R в полосах (1 = моно, 0 = независимые каналы) до и после; потеря в моно = изменение "
          "громкости суммы (L+R)/2. Неравномерность = размах АЧХ одного канала (L) на сетке 1/24 октавы 500 Гц – 5 кГц.\n\n";
    const double rate = 48000.0;
    md << "| Сценарий | Режим Space | Корр. 1 кГц до→после | Корр. 2,5 кГц до→после | Моно, громкость | Моно, макс. полоса | Неравномерность L |\n|---|---|---|---|---|---|---|\n";
    for (auto make : { guitarVsVoice, padVsVoice })
    {
        const auto sc = make (rate, quick ? 5.0 : 8.0);
        for (int mode = 0; mode < 3; ++mode)
        {
            RunOptions o;
            o.rate = rate;
            o.params = defaults();
            o.params.spaceMode = (ff::SpaceMode) mode;
            ff::TrackEngine e;
            const auto r = run (sc.track, &sc.reference, o, &e);
            Stereo in;
            in.l = delayed (sc.track.l, r.latency);
            in.r = delayed (sc.track.r, r.latency);
            const size_t from = steadyFrom (rate);
            const double c1i = bandCorrelation (in, rate, 1000.0, 2.0, from), c1o = bandCorrelation (r.out, rate, 1000.0, 2.0, from);
            const double c2i = bandCorrelation (in, rate, 2500.0, 2.0, from), c2o = bandCorrelation (r.out, rate, 2500.0, 2.0, from);
            const auto mIn = mid (in), mOut = mid (r.out);
            const double monoLoss = energyDb (mOut, from) - energyDb (mIn, from);
            double worstBand = 0.0;
            for (double hz : { 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 })
                worstBand = std::min (worstBand, bandDb (mOut, rate, hz, 1.4, from) - bandDb (mIn, rate, hz, 1.4, from));
            // Ripple of one channel's response (the decorrelators are comb-like in L or R alone).
            std::vector<double> grid;
            for (double hz = 500.0; hz <= 5000.0; hz *= std::pow (2.0, 1.0 / 24.0))
                grid.push_back (hz);
            auto chain = frozenChain (e);
            Stereo imp (1u << 15);
            imp.l[0] = imp.r[0] = 1.0f;
            for (size_t pos = 0; pos < imp.size(); pos += 512)
                chain.process (imp.l.data() + pos, imp.r.data() + pos, 512);
            double lo = 1e9, hi = -1e9;
            for (double hz : grid)
            {
                std::complex<double> acc {};
                for (size_t i = 0; i < imp.size(); ++i)
                    acc += (double) imp.l[i] * std::polar (1.0, -2.0 * kPi * hz / rate * (double) i);
                const double db = 20.0 * std::log10 (std::abs (acc) + 1e-12);
                lo = std::min (lo, db);
                hi = std::max (hi, db);
            }
            const char* names[] = { "Spread", "Pan Away", "Decorrelate" };
            md << "| " << sc.name << " | " << names[mode] << " | " << f2 (c1i) << " → " << f2 (c1o) << " | " << f2 (c2i) << " → " << f2 (c2o)
               << " | " << f2 (monoLoss) << " дБ | " << f2 (worstBand) << " дБ | " << f1 (hi - lo) << " дБ |\n";
        }
    }
    md << "\nВ моно Side вычитается, поэтому декорреляторы в моно не дают гребёнки: моно слышит только вырез Mid. Неравномерность "
          "одного канала — это гребёнчатая окраска, которую слышно в стерео при сильном Space (оценивать на слух).\n";
}

//==============================================================================
void suiteTransients()
{
    md << "\n## 6. Атаки и время реакции\n\n";
    const double rate = 48000.0;

    // (a) Transients of the yielding track: snare hits under a voice.
    {
        const auto sc = snareVsVoice (rate, quick ? 4.0 : 8.0);
        RunOptions o;
        o.rate = rate;
        o.params = defaults();
        const auto r = run (sc.track, &sc.reference, o);
        const auto in = delayed (sc.track.l, r.latency);
        double ratioIn = 0, ratioOut = 0, pre = -300.0;
        int hits = 0;
        for (double t = 2.0; t + 0.5 < (double) in.size() / rate; t += 0.5)
        {
            const size_t on = (size_t) (t * rate) + (size_t) r.latency;
            const size_t a = on, b = on + (size_t) (0.005 * rate), c = on + (size_t) (0.060 * rate);
            ratioIn += energyDb (in, a, b) - energyDb (in, b, c);
            ratioOut += energyDb (r.out.l, a, b) - energyDb (r.out.l, b, c);
            pre = std::max (pre, energyDb (r.out.l, on - (size_t) (0.010 * rate), on) - energyDb (r.out.l, a, c));
            ++hits;
        }
        md << "**Атаки уступающего трека** (малый под вокалом): отношение «первые 5 мс / следующие 55 мс» до "
           << f2 (ratioIn / hits) << " дБ, после " << f2 (ratioOut / hits) << " дБ (изменение " << f2 ((ratioOut - ratioIn) / hits)
           << " дБ). Энергия за 10 мс ДО удара: " << f1 (pre) << " дБ относительно удара (предэхо).\n\n";
    }

    // (b) How fast the track makes room when the reference starts and how fast it comes back.
    md << "**Время реакции.** Трек — ровный розовый шум, референс — тон 2 кГц, 300 мс есть / 700 мс нет. Время отсчитывается от начала тона "
          "(минус = трек уступил раньше, это работа упреждения 30 мс).\n\n";
    md << "| Скорость, буфер | Освобождение до 50% | до 90% | Возврат до 50% | Глубина |\n|---|---|---|---|---|\n";
    const std::pair<float, int> cases[] = { { 0.0f, 256 }, { 0.3f, 256 }, { 1.0f, 256 }, { 1.0f, 1024 }, { 1.0f, 2048 }, { 0.3f, 2048 } };
    for (const auto& [speed, block] : cases)
    {
        const std::string label = std::string (speed == 0.0f ? "Rider" : speed == 1.0f ? "Duck" : "30% (по умолч.)") + ", " + std::to_string (block);
        const double seconds = quick ? 4.0 : 8.0;
        const auto trackSig = dual (pink (rate, seconds, 0.1f, 41));
        auto t = tone (rate, seconds, 0.1f, 2000.0);
        for (size_t i = 0; i < t.size(); ++i)
        {
            const double ph = std::fmod ((double) i / rate, 1.0);
            const double env = ph < 0.3 ? std::min (1.0, ph / 0.002) : std::max (0.0, 1.0 - (ph - 0.3) / 0.002);
            t[i] *= (float) env;
        }
        const auto refSig = dual (t);
        RunOptions o;
        o.rate = rate;
        o.params = defaults();
        o.params.speed = speed;
        o.params.spaceAmount = 0.0f;   // EQ only: the Mid level is the whole story
        o.block = block;
        const auto r = run (trackSig, &refSig, o);
        const auto in = delayed (mid (trackSig), r.latency);
        const auto out = mid (r.out);
        // Band envelope at 2 kHz in 2 ms steps, averaged over the periods after the first two.
        // Windows of 4 ms from 40 ms before the onset; in the output timeline the onset sits at
        // its input time plus the latency (the output is delayed by the lookahead).
        const size_t step = (size_t) (0.002 * rate);
        const int steps = 520, pre = 20;   // k = pre is the onset
        std::vector<double> att (steps, 0.0);
        int periods = 0;
        for (double p0 = 2.0; p0 + 1.0 <= seconds; p0 += 1.0, ++periods)
            for (int k = 0; k < steps; ++k)
            {
                const size_t a = (size_t) (p0 * rate) + (size_t) r.latency + (size_t) k * step - (size_t) pre * step - step;
                att[(size_t) k] += bandDb (in, rate, 2000.0, 4.0, a, a + step * 2) - bandDb (out, rate, 2000.0, 4.0, a, a + step * 2);
            }
        for (auto& v : att)
            v /= std::max (1, periods);
        // Times are relative to the tone's start, which sits at k = 0 (the window looks 8 ms ahead: shift by 4 ms).
        double depth = 0.0;
        for (int k = pre + 100; k < pre + 150; ++k)
            depth = std::max (depth, att[(size_t) k]);
        auto firstAbove = [&] (double frac, int from, int to) { for (int k = from; k < to; ++k) if (att[(size_t) k] >= frac * depth) return k; return -1; };
        auto firstBelow = [&] (double frac, int from, int to) { for (int k = from; k < to; ++k) if (att[(size_t) k] <= frac * depth) return k; return -1; };
        const int t50 = firstAbove (0.5, 0, pre + 150), t90 = firstAbove (0.9, 0, pre + 150), r50 = firstBelow (0.5, pre + 152, steps);
        auto ms = [&] (int k) { return (double) (k - pre) * 2.0; };
        md << "| " << label << " | " << (t50 < 0 ? std::string ("—") : f1 (ms (t50)) + " мс") << " | " << (t90 < 0 ? std::string ("—") : f1 (ms (t90)) + " мс")
           << " | " << (r50 < 0 ? std::string ("> 700 мс (не успел до следующего тона)") : f1 (ms (r50) - 300.0) + " мс после конца") << " | " << f1 (depth) << " дБ |\n";
    }
    md << "\nОкно измерения 4 мс, точность около ±2 мс. Отрицательное время = трек начал уступать до начала тона (упреждение).\n";
}

//==============================================================================
void suiteStability()
{
    md << "\n## 7. Стабильность во времени (дрожание, «пампинг»)\n\nСтационарные трек и референс: в идеале подавление стоит на месте. "
          "Разброс = стандартное отклонение общего освобождения по кадрам (худшая полоса); добавленная модуляция = насколько больше "
          "«дрожит» уровень трека в полосе 2 кГц (окна 20 мс) после обработки, чем до.\n\n";
    const double rate = 48000.0, seconds = quick ? 6.0 : 12.0;
    auto refNoise = pink (rate, seconds, 0.08f, 51);
    {
        ff::BiquadState a, b;
        const auto c = ff::BiquadCoeffs::bandpass (rate, 2000.0, 1.0);
        for (auto& v : refNoise)
            v = b.process (a.process (v, c), c);
    }
    const auto ref = dual (refNoise);
    const auto trk = dual (pink (rate, seconds, 0.1f, 52));
    md << "| Скорость | Sharp | Разброс освобождения | Средняя глубина | Добавленная модуляция 2 кГц |\n|---|---|---|---|---|\n";
    for (float speed : { 0.3f, 1.0f })
        for (float sharp : { 0.0f, 1.0f })
        {
            RunOptions o;
            o.rate = rate;
            o.params = defaults();
            o.params.speed = speed;
            o.params.sharp = sharp;
            o.params.sharpStep = ff::sharpStepFor (sharp);
            const auto r = run (trk, &ref, o);
            double worstStd = 0.0, meanDepth = 0.0;
            for (int b = 0; b < ff::kNumBands; ++b)
            {
                double s = 0, s2 = 0;
                int n = 0;
                for (size_t k = r.budgets.size() / 3; k < r.budgets.size(); ++k)
                {
                    const double v = r.budgets[k].eq[(size_t) b] + r.budgets[k].space[(size_t) b];
                    s += v, s2 += v * v, ++n;
                }
                const double m = s / n;
                worstStd = std::max (worstStd, std::sqrt (std::max (0.0, s2 / n - m * m)));
                meanDepth = std::max (meanDepth, m);
            }
            auto modulation = [&] (const Mono& x, int lat) {
                std::vector<double> v;
                const size_t w = (size_t) (0.020 * rate);
                for (size_t a = (size_t) (seconds / 3.0 * rate) + (size_t) lat; a + w < x.size(); a += w)
                    v.push_back (bandDb (x, rate, 2000.0, 4.0, a, a + w));
                double s = 0, s2 = 0;
                for (double d : v) s += d, s2 += d * d;
                const double m = s / (double) v.size();
                return std::sqrt (std::max (0.0, s2 / (double) v.size() - m * m));
            };
            const double modIn = modulation (delayed (mid (trk), r.latency), r.latency), modOut = modulation (mid (r.out), r.latency);
            md << "| " << (speed == 1.0f ? "Duck" : "30%") << " | " << (int) (sharp * 100) << "% | " << f2 (worstStd) << " дБ | " << f1 (meanDepth)
               << " дБ | " << f2 (modOut - modIn) << " дБ |\n";
        }
    md << "\nСлучайный шум сам по себе «дрожит», поэтому важна разница после − до, а не абсолютное значение.\n";

    // Moving narrow bells following a vibrato and a fast sweep: no clicks, nothing unstable.
    md << "\n**Подвижные узкие колокола (Sharp 100%).** Референс — тон 2 кГц с вибрато ±50 центов 5 Гц, затем быстрый свип 200 Гц → 8 кГц за 1 с.\n\n";
    for (int test = 0; test < 2; ++test)
    {
        Mono refTone;
        if (test == 0)
            refTone = tone (rate, 6.0, 0.05f, 2000.0, 50.0, 5.0);
        else
        {
            refTone.resize ((size_t) (rate * 6.0));
            double phase = 0.0;
            for (size_t i = 0; i < refTone.size(); ++i)
            {
                const double t = std::fmod ((double) i / rate, 1.0);
                phase += 2.0 * kPi * 200.0 * std::pow (40.0, t) / rate;
                refTone[i] = 0.05f * (float) std::sin (phase);
            }
        }
        const auto refS = dual (refTone);
        const auto trkS = dual (pink (rate, 6.0, 0.1f, 61));
        double clicks[2] {};
        bool finite = true;
        for (int s = 0; s < 2; ++s)
        {
            RunOptions o;
            o.rate = rate;
            o.params = defaults();
            o.params.sharp = s == 0 ? 0.0f : 1.0f;
            o.params.sharpStep = ff::sharpStepFor (o.params.sharp);
            const auto r = run (trkS, &refS, o);
            finite = finite && allFinite (r.out);
            clicks[s] = peakSecondDifference (r.out.l, steadyFrom (rate), r.out.size());
        }
        const double inClicks = peakSecondDifference (trkS.l, steadyFrom (rate), trkS.size());
        md << "- " << (test == 0 ? "Вибрато" : "Быстрый свип") << ": пик 2-й разности выход/вход — Sharp 0%: " << f2 (clicks[0] / inClicks)
           << ", Sharp 100%: " << f2 (clicks[1] / inClicks) << " (1,0 = как во входе, щелчков нет)\n";
        hard (finite, std::string ("подвижные фильтры устойчивы: ") + (test == 0 ? "вибрато" : "быстрый свип"));
    }
}

//==============================================================================
void suiteCpu()
{
    md << "\n## 8. Нагрузка на процессор\n\nСтерео, сценарий «гитара → вокал». Каждый прогон повторяется, для каждого блока берётся самый быстрый "
          "из повторов (так фоновые задачи машины не мешают). % — доля реального времени одного ядра. **Числа этой машины** (облачный "
          "контейнер); на компьютере пользователя они будут другими, сравнивать стоит только между собой.\n\n";
    md << "| Частота | Блок | Sharp | В среднем | Самый тяжёлый блок |\n|---|---|---|---|---|\n";
    for (double rate : { 48000.0, 96000.0, 192000.0 })
        for (int block : { 32, 128, 512 })
            for (float sharp : { 0.0f, 1.0f })
            {
                if (quick && (rate > 50000.0 || block == 128))
                    continue;
                const double seconds = 3.0;
                const auto sc = guitarVsVoice (rate, seconds);
                const size_t blocks = (size_t) (seconds * rate) / (size_t) block;
                std::vector<double> best (blocks, 1e9);
                for (int rep = 0; rep < 3; ++rep)
                {
                    ff::TrackEngine e;
                    e.prepare (rate, block);
                    ff::Analyzer ra;
                    ra.prepare (rate);
                    auto tr = sc.track;
                    auto rf = sc.reference;
                    auto p = defaults();
                    p.sharp = sharp;
                    p.sharpStep = ff::sharpStepFor (sharp);
                    for (size_t k = 0; k < blocks; ++k)
                    {
                        const size_t pos = k * (size_t) block;
                        ra.process (rf.l.data() + pos, rf.r.data() + pos, block);
                        ff::ReferenceSnapshot snap;
                        snap.valid = true;
                        snap.midDb = ra.midDb();
                        snap.hasFine = true;
                        snap.fineMidDb = ra.fineMidDb();
                        const auto t0 = std::chrono::steady_clock::now();
                        e.process (tr.l.data() + pos, tr.r.data() + pos, block, p, snap);
                        best[k] = std::min (best[k], std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now() - t0).count());
                    }
                }
                double sum = 0, worst = 0;
                for (size_t k = blocks / 4; k < blocks; ++k)
                    sum += best[k], worst = std::max (worst, best[k]);
                const double blockUs = 1.0e6 * block / rate;
                md << "| " << rate / 1000.0 << " кГц | " << block << " | " << (int) (sharp * 100) << "% | " << f1 (100.0 * sum / (double) (blocks - blocks / 4) / blockUs)
                   << "% | " << f1 (100.0 * worst / blockUs) << "% блока |\n";
            }
}

//==============================================================================
void suiteRobustness()
{
    md << "\n## 9. Устойчивость: крайние случаи\n\n";
    const double rate = 48000.0;
    const auto sc = guitarVsVoice (rate, 3.0);
    auto check = [&] (const std::string& what, const Stereo& track, const Stereo* ref, ff::TrackParams p, double r = 48000.0, int block = 256, bool expectFinite = true) {
        RunOptions o;
        o.rate = r;
        o.block = block;
        o.params = p;
        const auto res = run (track, ref, o);
        const bool finite = allFinite (res.out);
        if (expectFinite)
            hard (finite, what);
        return res;
    };
    auto p = defaults();
    // Extreme settings.
    auto extreme = p;
    extreme.amount = 1.0f; extreme.hubAmount = 2.0f; extreme.spaceAmount = 2.0f; extreme.hubSpace = 1.0f;
    extreme.eqDepthDb = 12.0f; extreme.monoSafetyDb = 12.0f; extreme.sensitivityDb = 12.0f; extreme.rangeLowHz = 20.0f; extreme.rangeHighHz = 20000.0f;
    extreme.bassMonoHz = 40.0f; extreme.sharp = 1.0f; extreme.sharpStep = 4; extreme.speed = 1.0f; extreme.attackMs = 1.0f; extreme.releaseMs = 20.0f;
    check ("крайние настройки (всё на максимум, атака 1 мс, релиз 20 мс)", sc.track, &sc.reference, extreme);
    // Signals.
    Stereo square (sc.track.size());
    for (size_t i = 0; i < square.size(); ++i)
        square.l[i] = square.r[i] = ((i / 120) % 2) ? 1.0f : -1.0f;
    check ("полный размах (меандр 0 дБFS)", square, &sc.reference, p);
    Stereo dc (sc.track.size());
    for (size_t i = 0; i < dc.size(); ++i)
        dc.l[i] = dc.r[i] = 0.5f;
    check ("постоянная составляющая 0,5", dc, &sc.reference, p);
    Stereo silence (sc.track.size());
    check ("тишина на треке и референсе", silence, &silence, p);
    // Sample rates outside the usual set.
    for (double r : { 22050.0, 384000.0 })
    {
        const auto s2 = guitarVsVoice (r, 2.0);
        check ("частота " + f1 (r / 1000.0) + " кГц", s2.track, &s2.reference, p, r);
    }
    // One NaN (or Inf) sample in the input: does the output recover?
    for (int kind = 0; kind < 2; ++kind)
    {
        auto bad = sc.track;
        bad.l[(size_t) rate] = kind == 0 ? std::nanf ("") : INFINITY;
        RunOptions o;
        o.rate = rate;
        o.params = p;
        const auto res = run (bad, &sc.reference, o);
        bool recovered = true;
        for (size_t i = res.out.size() - (size_t) rate / 2; i < res.out.size(); ++i)
            recovered = recovered && std::isfinite (res.out.l[i]) && std::isfinite (res.out.r[i]);
        hard (recovered, std::string (kind == 0 ? "NaN" : "Inf") + " в одном сэмпле входа: выход восстанавливается сам");
    }
    // A NaN in the reference's audio: does it reach the track that yields to it (through the analysis)?
    {
        auto badRef = sc.reference;
        badRef.l[(size_t) rate] = std::nanf ("");
        RunOptions o;
        o.rate = rate;
        o.params = p;
        const auto res = run (sc.track, &badRef, o);
        bool clean = allFinite (res.out);
        md << "- NaN в одном сэмпле **референса**: трек, который ему уступает, " << (clean ? "не пострадал" : "**тоже начинает выдавать NaN** (через анализ референса)") << "\n";
    }
    // Denormals: the core without flush-to-zero, going from signal to silence.
    {
        Stereo x (sc.track.size() * 2);
        for (size_t i = 0; i < sc.track.size(); ++i)
            x.l[i] = sc.track.l[i], x.r[i] = sc.track.r[i];
        auto timed = [&] (bool ftz) {
            RunOptions o;
            o.rate = rate;
            o.params = p;
            o.ftz = ftz;
            const auto t0 = std::chrono::steady_clock::now();
            run (x, &sc.reference, o);
            return std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        };
        const double with = timed (true), without = timed (false);
        md << "- Денормалы: прогон «сигнал → тишина» без flush-to-zero занимает " << f2 (without / with) << "× от прогона с ним "
           << "(в плагине FTZ включён через JUCE ScopedNoDenormals).\n";
    }
}

//==============================================================================
void report (const std::string& path)
{
    md << "# FreqFreaks — отчёт лаборатории качества\n\n"
       << "Сгенерировано программой `freqfreaks_lab` (tests/lab) на реальном ядре DSP" << (quick ? " (быстрый режим)" : "") << ". "
       << "Сигналы синтетические и воспроизводимые (свой генератор случайных чисел). Это объективные измерения; "
       << "оценка «звучит лучше / хуже» требует прослушивания.\n";
    suiteLatency();
    suiteBlockInvariance();
    suiteResponse();
    suiteLoudness();
    suiteStereo();
    suiteTransients();
    suiteStability();
    suiteCpu();
    suiteRobustness();
    md << "\n---\nЖёстких проверок не пройдено: " << hardFailures << ". Известных проблем: " << knownIssues << ".\n";
    FILE* f = std::fopen (path.c_str(), "wb");
    if (f != nullptr)
    {
        const auto s = md.str();
        std::fwrite (s.data(), 1, s.size(), f);
        std::fclose (f);
    }
    std::printf ("report: %s (%d hard failures)\n", path.c_str(), hardFailures);
}

//==============================================================================
/** Report on a dry track, the same track after processing (aligned), and the reference. */
void describe (const Stereo& in, const Stereo& outSig, const Stereo& reference, double rate, const std::vector<ff::Budget>* budgets)
{
    const size_t from = (size_t) std::min ((double) in.size() / 4.0, rate);
    md << "| Показатель | До | После |\n|---|---|---|\n";
    md << "| Громкость K (без гейта) | " << f2 (loudnessK (in, rate, from)) << " | " << f2 (loudnessK (outSig, rate, from)) << " |\n";
    const double frames = (double) (in.size() - from);
    md << "| Уровень в моно (Mid), дБFS RMS | " << f2 (energyDb (mid (in), from) - 10.0 * std::log10 (frames)) << " | "
       << f2 (energyDb (mid (outSig), from) - 10.0 * std::log10 (frames)) << " |\n";
    for (double hz : { 250.0, 1000.0, 2500.0, 6000.0 })
        md << "| Корреляция L/R " << hz << " Гц | " << f2 (bandCorrelation (in, rate, hz, 2.0, from)) << " | " << f2 (bandCorrelation (outSig, rate, hz, 2.0, from)) << " |\n";
    md << "\n| Полоса | Изменение уровня трека | Уровень референса |\n|---|---|---|\n";
    const auto refMid = mid (reference);
    for (double hz : { 60.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 })
        md << "| " << hz << " Гц | " << f2 (bandDb (mid (outSig), rate, hz, 1.4, from) - bandDb (mid (in), rate, hz, 1.4, from)) << " дБ | "
           << f1 (bandDb (refMid, rate, hz, 1.4, from) - 10.0 * std::log10 ((double) (refMid.size() - std::min (from, refMid.size())) + 1.0)) << " дБ |\n";
    // Stability of the change, measured on the audio itself (works for any plug-in's render):
    // the level difference in 50 ms windows in the band where the reference is loudest.
    double loudHz = 1000.0, loudDb = -300.0;
    for (double hz : { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0 })
    {
        const double d = bandDb (refMid, rate, hz, 1.4, from);
        if (d > loudDb) loudDb = d, loudHz = hz;
    }
    std::vector<double> diffs;
    const size_t w = (size_t) (0.05 * rate);
    const auto mi = mid (in), mo = mid (outSig);
    for (size_t a = from; a + w < in.size(); a += w)
    {
        const double di = bandDb (mi, rate, loudHz, 2.0, a, a + w), dout = bandDb (mo, rate, loudHz, 2.0, a, a + w);
        if (di > -200.0)
            diffs.push_back (dout - di);
    }
    double s = 0, s2 = 0;
    for (double v : diffs) s += v, s2 += v * v;
    const double n = std::max<double> (1.0, (double) diffs.size());
    md << "\nВ полосе, где референс громче всего (" << loudHz << " Гц): средний вырез " << f2 (s / n) << " дБ, колебание во времени (σ, окна 50 мс) "
       << f2 (std::sqrt (std::max (0.0, s2 / n - (s / n) * (s / n)))) << " дБ.\n";
    if (budgets != nullptr && ! budgets->empty())
    {
        double maxDepth = 0.0;
        for (size_t k = budgets->size() / 4; k < budgets->size(); ++k)
            for (int b = 0; b < ff::kNumBands; ++b)
                maxDepth = std::max (maxDepth, (double) ((*budgets)[k].eq[(size_t) b] + (*budgets)[k].space[(size_t) b]));
        md << "Самое сильное освобождение по оценке FreqFreaks: " << f1 (maxDepth) << " дБ.\n";
    }
    md << "Пик 2-й разности выход/вход (щелчки): " << f2 (peakSecondDifference (outSig.l, from, outSig.size()) / std::max (1e-9, peakSecondDifference (in.l, from, in.size()))) << ".\n";
}

/** Delay of b against a (b later), by cross-correlation over +-maxLag samples of the Mid. */
int findLag (const Stereo& a, const Stereo& b, int maxLag)
{
    const auto ma = mid (a), mb = mid (b);
    const size_t len = std::min ({ ma.size(), mb.size(), (size_t) 48000 * 20 });
    double best = -1e300;
    int bestLag = 0;
    for (int lag = 0; lag <= maxLag; ++lag)
    {
        double c = 0.0;
        for (size_t i = (size_t) lag; i < len; i += 2)
            c += (double) ma[i - (size_t) lag] * mb[i];
        if (c > best)
            best = c, bestLag = lag;
    }
    return bestLag;
}

int compare (int argc, char** argv)
{
    // compare <dry.wav> <processed.wav> <reference.wav> <out-dir>: measure someone's render.
    Stereo dry, processed, reference;
    double r1 = 0, r2 = 0, r3 = 0;
    if (argc < 6 || ! readWav (argv[2], dry, r1) || ! readWav (argv[3], processed, r2) || ! readWav (argv[4], reference, r3))
    {
        std::printf ("cannot read the WAV files\n");
        return 2;
    }
    if (std::abs (r1 - r2) > 0.5 || std::abs (r1 - r3) > 0.5)
    {
        std::printf ("the files have different sample rates\n");
        return 2;
    }
    const int lag = findLag (dry, processed, (int) (0.2 * r1));
    Stereo aligned;
    aligned.l = delayed (dry.l, lag);
    aligned.r = delayed (dry.r, lag);
    const size_t n = std::min (aligned.size(), processed.size());
    aligned.l.resize (n); aligned.r.resize (n); processed.l.resize (n); processed.r.resize (n);
    md << "# Отчёт по рендеру\n\nИсходник: `" << argv[2] << "`, рендер: `" << argv[3] << "`, референс: `" << argv[4] << "`, " << r1
       << " Гц. Задержка рендера найдена по корреляции: " << lag << " сэмплов (" << f1 (lag * 1000.0 / r1) << " мс).\n\n";
    describe (aligned, processed, reference, r1, nullptr);
    const std::string path = std::string (argv[5]) + "/report.md";
    FILE* f = std::fopen (path.c_str(), "wb");
    if (f != nullptr)
    {
        const auto s = md.str();
        std::fwrite (s.data(), 1, s.size(), f);
        std::fclose (f);
    }
    std::printf ("wrote %s\n", path.c_str());
    return 0;
}

int stems (int argc, char** argv)
{
    if (argc < 5)
        return 2;
    Stereo track, reference;
    double rate = 48000.0, rate2 = 0.0;
    if (! readWav (argv[2], track, rate) || ! readWav (argv[3], reference, rate2))
    {
        std::printf ("cannot read the WAV files (PCM 16/24/32 or float 32)\n");
        return 2;
    }
    if (std::abs (rate - rate2) > 0.5)
    {
        std::printf ("the two files have different sample rates\n");
        return 2;
    }
    const std::string outDir = argv[4];
    RunOptions o;
    o.rate = rate;
    o.params = defaults();
    for (int i = 5; i + 1 < argc; i += 2)
    {
        const std::string k = argv[i];
        const float v = (float) std::atof (argv[i + 1]);
        if (k == "--amount") o.params.amount = v;
        if (k == "--space") o.params.spaceAmount = v;
        if (k == "--sharp") { o.params.sharp = v; o.params.sharpStep = ff::sharpStepFor (v); }
        if (k == "--speed") o.params.speed = v;
    }
    const auto r = run (track, &reference, o);
    Stereo in;
    in.l = delayed (track.l, r.latency);
    in.r = delayed (track.r, r.latency);
    Stereo delta (in.size());
    for (size_t i = 0; i < in.size(); ++i)
        delta.l[i] = in.l[i] - r.out.l[i], delta.r[i] = in.r[i] - r.out.r[i];
    writeWav (outDir + "/processed.wav", r.out, rate);
    writeWav (outDir + "/delta.wav", delta, rate);

    md << "# FreqFreaks — отчёт по вашим стемам\n\nТрек: `" << argv[2] << "`, референс: `" << argv[3] << "`, " << rate << " Гц, "
       << f1 ((double) in.size() / rate) << " с. Amount " << f2 (o.params.amount) << ", Space " << f2 (o.params.spaceAmount) << ", Sharp " << f2 (o.params.sharp) << ".\n\n";
    describe (in, r.out, reference, rate, &r.budgets);
    md << "\nФайлы: `processed.wav` (обработанный трек, с задержкой плагина) и `delta.wav` (что убрано). Прослушайте оба.\n";
    const std::string path = outDir + "/report.md";
    FILE* f = std::fopen (path.c_str(), "wb");
    if (f != nullptr)
    {
        const auto s = md.str();
        std::fwrite (s.data(), 1, s.size(), f);
        std::fclose (f);
    }
    std::printf ("wrote %s, processed.wav, delta.wav\n", path.c_str());
    return 0;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc >= 3 && std::string (argv[1]) == "report")
    {
        quick = argc >= 4 && std::string (argv[3]) == "--quick";
        report (argv[2]);
        return hardFailures == 0 ? 0 : 1;
    }
    if (argc >= 5 && std::string (argv[1]) == "stems")
        return stems (argc, argv);
    if (argc >= 6 && std::string (argv[1]) == "compare")
        return compare (argc, argv);
    std::printf ("usage:\n  freqfreaks_lab report <report.md> [--quick]\n"
                 "  freqfreaks_lab stems <track.wav> <reference.wav> <out-dir> [--amount 0.7] [--space 1] [--sharp 0] [--speed 0.3]\n"
                 "  freqfreaks_lab compare <dry.wav> <processed.wav> <reference.wav> <out-dir>\n");
    return 2;
}
