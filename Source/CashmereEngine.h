// =============================================================================
//  Lustre TX — transformer / "Cashmere" style saturation engine
//
//  CashmereZones.h filters the inputs at the original rate, then each active
//  colour uses its own oversampled knee and flux stages. Their differences
//  from linear are added to the delayed full-range tone path before Zener.
//  With both colours off the transformer stays on the full-range path.
//
//    x ─► Tilt (low + high shelf: the tonal change Cashmere produces)
//      ─► Emphasis E (band weighting of the drive: Red = highs, Blue = lows)
//      ─► Class-A stage: adjustable-knee saturator with program-dependent bias
//      ─► De-emphasis E^-1 (exact inverse, so emphasis changes WHERE it
//         distorts, not the frequency response)
//      ─► Transformer core (flux = integral of voltage -> lows saturate first)
//         + even-order flux term (remanence): low-frequency 2nd harmonic
//         + hysteresis (Rayleigh loop): low/mid-level odd harmonics
//      ─► Zener soft clip (diode-style, mildly asymmetric)
//      ─► 20 kHz limit on the whole wet signal (16th-order elliptic)
//      ─► DC block
//
//  Every stage is driven by a Voicing: a small set of numbers. The base
//  settings are in VoicingTables.h; Voicings.h builds the final sound.
// =============================================================================
#pragma once

#include "FastMath.h"
#include <juce_dsp/juce_dsp.h>
#include "KneeFeedback.h"
#include "SubsonicGuard.h"
#include "ColourFeedback.h"
#include "ProgramFeedback.h"
#include "RedDepth.h"
#if JUCE_MAC || JUCE_IOS
 #include <Accelerate/Accelerate.h>
#endif
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <memory>
#include <vector>

namespace lustre
{

static constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1 = 0, z2 = 0;

    inline double process (double x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    void reset() noexcept { z1 = z2 = 0; }

    void setCoeffs (double nb0, double nb1, double nb2, double a0, double na1, double na2) noexcept
    {
        const double ia0 = 1.0 / a0;
        b0 = nb0 * ia0; b1 = nb1 * ia0; b2 = nb2 * ia0;
        a1 = na1 * ia0; a2 = na2 * ia0;
    }

    // Exact inverse of another (minimum-phase) biquad: swap poles and zeros.
    void setInverseOf (const Biquad& o) noexcept
    {
        const double ib0 = 1.0 / o.b0;
        b0 = ib0; b1 = o.a1 * ib0; b2 = o.a2 * ib0;
        a1 = o.b1 * ib0; a2 = o.b2 * ib0;
    }

    void setShelf (double fs, double f, double gainDb, bool high) noexcept
    {
        const double A = std::pow (10.0, gainDb / 40.0);
        const double w0 = 2.0 * kPi * juce::jlimit (5.0, fs * 0.45, f) / fs;
        const double cw = std::cos (w0), sw = std::sin (w0);
        const double alpha = sw * 0.5 * std::sqrt (2.0);   // S = 1
        const double sA = 2.0 * std::sqrt (A) * alpha;
        if (high)
            setCoeffs (A * ((A + 1) + (A - 1) * cw + sA), -2 * A * ((A - 1) + (A + 1) * cw),
                       A * ((A + 1) + (A - 1) * cw - sA), (A + 1) - (A - 1) * cw + sA,
                       2 * ((A - 1) - (A + 1) * cw), (A + 1) - (A - 1) * cw - sA);
        else
            setCoeffs (A * ((A + 1) - (A - 1) * cw + sA), 2 * A * ((A - 1) - (A + 1) * cw),
                       A * ((A + 1) - (A - 1) * cw - sA), (A + 1) + (A - 1) * cw + sA,
                       -2 * ((A - 1) + (A + 1) * cw), (A + 1) + (A - 1) * cw - sA);
    }
};

// ---------------------------------------------------------------------------
//  16th-order elliptic low-pass: flat (0.05 dB) to 19 kHz, >= 100 dB down
//  from 20 kHz. Built at run time from the normalised analog prototype
//  (scipy.signal.ellipap(16, 0.05, 100)) with a pre-warped bilinear
//  transform, so it is exact at any sample rate / oversampling factor.
//  Below ~10 kHz it behaves like a pure delay of ~64 us (delaySeconds).
// ---------------------------------------------------------------------------
struct Elliptic20k
{
    std::array<Biquad, 8> s;
    double designedFs = 0.0, delaySeconds = 0.0;
    bool active = true;   // off when the whole band is already below 20 kHz (very low sample rates)

    void design (double fs, double fPass = 19000.0)
    {
        if (fs == designedFs) return;
        designedFs = fs;
        active = fPass < 0.4 * fs;
        delaySeconds = 0.0;
        if (! active) return;
        static const double zIm[8] { 1.04546530302, 1.05603555099, 1.08229631951, 1.13773543041,
                                     1.25461108269, 1.51977184535, 2.25297697863, 6.32177068587 };
        static const double pRe[8] { -0.31108679518, -0.249260474623, -0.167768623732, -0.10064298789,
                                     -0.0561824626172, -0.0296010844764, -0.0140436106876, -0.00411499968167 };
        static const double pIm[8] { 0.180957219179, 0.498979706729, 0.722569460736, 0.858229102191,
                                     0.934049306874, 0.974378087143, 0.994576199825, 1.00291520509 };
        const double K = 2.0 * fs, K2 = K * K;
        const double wp = K * std::tan (kPi * fPass / fs);           // pre-warped passband edge
        for (int i = 0; i < 8; ++i)
        {
            const double wz2 = std::pow (zIm[7 - i] * wp, 2.0);     // highest-Q pole <-> nearest zero
            const double c1 = -2.0 * pRe[i] * wp;
            const double c0 = (pRe[i] * pRe[i] + pIm[i] * pIm[i]) * wp * wp;
            const double g = c0 / wz2;                              // unity gain at DC per section
            s[(size_t) i].setCoeffs (g * (K2 + wz2), g * 2.0 * (wz2 - K2), g * (K2 + wz2),
                                     K2 + c1 * K + c0, 2.0 * (c0 - K2), K2 - c1 * K + c0);
        }
        // low-frequency group delay (phase slope at 200 Hz)
        const double f = 200.0;
        const std::complex<double> z = std::polar (1.0, -2.0 * kPi * f / fs);
        std::complex<double> H = 1.0;
        for (auto& b : s) H *= (b.b0 + b.b1 * z + b.b2 * z * z) / (1.0 + b.a1 * z + b.a2 * z * z);
        delaySeconds = -std::arg (H) / (2.0 * kPi * f);
    }
    void reset() noexcept { for (auto& b : s) b.reset(); }
    inline double process (double x) noexcept { if (! active) return x; for (auto& b : s) x = b.process (x); return x; }
};

// Crystal Drive clip constants (see zenerClip below)
static constexpr double kZenerCeil = 1.3;    // negative ceiling at DRIVE 15 (+2.3 dBFS); the positive one is lower, see kZenerAsym
static constexpr double kZenerDriveDb = 12.0;        // the DRIVE knob moves the ceiling this many dB over its range (Voicings.h)
static constexpr double kZenerDriveRef = 25.0 / 30.0; // DRIVE 25 = kZenerCeil, the original fixed Zener
static constexpr double kZenerKnee = 3.0;    // knee sharpness (zenerClip assumes 3: it uses cbrt)
static constexpr double kZenerAsym = 0.18;   // positive ceiling = (1 - this) x negative: H2 about 6-9 dB under H3

// ---------------------------------------------------------------------------
//  Voicing: everything that defines the sound at one control setting.
// ---------------------------------------------------------------------------
struct Voicing
{
    // linear tone (dB, Hz)
    double tiltH = 0.0, tiltHf = 5000.0, tiltL = 0.0, tiltLf = 100.0;
    // band weighting of the drive (dB at fixed corners)
    double emphH = 0.0, emphL = 0.0;
    // Class-A stage
    double drive = 0.05;    // input scale into the knee (higher = more distortion)
    double knee = 2.0;      // knee sharpness (1.5 soft .. 8 near-hard)
    double bias = 0.0;      // static asymmetry -> 2nd harmonic
    double biasEnv = 0.0;   // asymmetry that grows (> 0) or shrinks (< 0, bias / (1 + |biasEnv| env)) with the envelope
    // transformer core
    double core = 0.2;
    // Zener soft clip: amount (0 = off, 1 = on; glides) and ceiling (zenerClip)
    double zener = 0.0, zenerThr = kZenerCeil;
    // transformer even-order term (remanence / DC magnetisation): a smooth
    // rectifier of the flux, quadratic at low level, constant ratio when large
    double even = 0.0;        // strength (signed: sets the phase against the Class-A 2nd harmonic)
    double evenSat = 0.3;     // flux level where it turns from quadratic to linear
    double evenFc = 20.0;     // flux corner (Hz): below it the term is flat, above it falls 12 dB/oct
    // core hysteresis (Rayleigh loop on the flux, remembering the last reversal):
    // odd harmonics that grow 6 dB per 6 dB at low level, then fall once the
    // swing exceeds hystW, so they are strongest at low and middle levels
    double hyst = 0.0;        // loop strength (Rayleigh constant)
    double hystW = 0.1;       // swing where the loop stops growing
    double hystFc = 20.0;     // flux corner (Hz) for the hysteresis
    // broadband gain (applied only on request, see setApplyVoicingGain)
    double gainDb = 0.0;

    static constexpr int kNum = 20;
    // Members are distinct objects, not an array.
    static constexpr double Voicing::* fields[] {
        &Voicing::tiltH, &Voicing::tiltHf, &Voicing::tiltL, &Voicing::tiltLf,
        &Voicing::emphH, &Voicing::emphL, &Voicing::drive, &Voicing::knee,
        &Voicing::bias, &Voicing::biasEnv, &Voicing::core, &Voicing::zener,
        &Voicing::zenerThr, &Voicing::even, &Voicing::evenSat, &Voicing::evenFc,
        &Voicing::hyst, &Voicing::hystW, &Voicing::hystFc, &Voicing::gainDb
    };
    static_assert (std::size (fields) == kNum);
    double& operator[] (int i) noexcept { return this->*fields[i]; }
    double operator[] (int i) const noexcept { return this->*fields[i]; }

    // Routing is separate from the 20 voicing coefficients. A single colour uses
    // those coefficients directly. Both carries the two colours side by side.
    // Routing metadata, independent of the 20 voicing fields and host state.
    std::array<double, 2> feedback {};
    bool shaped = false;
    double transformerReturn = 0.0; // fixed return experiment
    std::array<double, 2> programReturns {}; // nominal Red and Blue returns
    double blueMix = 1.0; // Blue nonlinear contribution before Zener
    bool depth = false;   // Depth switch (RedDepth.h)
    double airSeconds = 0.0; // Air: delay per unit of pressure, set by the Red knob
    unsigned zones = 0;
    std::array<double, kNum> transformer {};
    std::array<std::array<double, kNum>, 2> colours {};
    Voicing colour (size_t index) const noexcept
    {
        Voicing result = *this;
        if (zones == 3)
            for (int j = 0; j < kNum; ++j) result[j] = colours[index][(size_t) j];
        result.zones = 0;
        result.zener = 0;
        return result;
    }

    static Voicing lerp (const Voicing& a, const Voicing& b, double t) noexcept
    {
        Voicing v;
        for (int i = 0; i < kNum; ++i) v[i] = a[i] + t * (b[i] - a[i]);
        return v;
    }
};
static_assert (std::is_trivially_copyable_v<Voicing>);

// ---------------------------------------------------------------------------
struct TransformerCore
{
    double rho = 0.999, lp = 0, prevErr = 0;
    double coreColour = 0, colourStep = 0;
    void setCorner (double fs, double fc) noexcept { rho = std::exp (-2.0 * kPi * fc / fs); }
    void reset() noexcept
    {
        lp = prevErr = 0;
        coreColour = 0;
    }
    // set the flux state, keeping the inverse filter consistent with it (prevErr is what
    // process() would have left for this flux; a mismatch would be amplified by 1/(1-rho))
    void setFlux (double flux, double drive) noexcept
    {
        const double d = juce::jmax (drive, 1.0e-6);
        lp = flux;
        prevErr = std::tanh (lp * d) / d - lp;
    }

    inline double process (double x, double drive) noexcept
    {
        const double g = 1.0 - rho;
        lp = rho * lp + g * x;                         // flux: DC gain 1, ~1/f above fc
        const double d = juce::jmax (drive, 1.0e-6);
        const double err = fast::tanh (lp * d) / d - lp;
        const double out = (err - rho * prevErr) / g;  // inverse of the LP (FIR, stable)
        prevErr = err;
        // The inverse flux filter differentiates the nonlinear error. Restrict
        // that correction to the low band so bass modulates less of the treble.
        // The linear path stays full bandwidth and acquires no extra delay.
        coreColour += colourStep * (out - coreColour);
        return x + coreColour;
    }
};

// knee(z) = z / (1 + |z|^n)^(1/n): soft (n~1.5) to near-hard (n~8), ceiling 1.
// Written with exp2 / log2 instead of pow: the same values to about 1e-16, and the knee is the
// engine's hottest spot (pow was half of all audio CPU, 2026-12-11). |z| = 0 gives log2 = -inf,
// exp2 (-inf) = 0, so the result is exactly z (needs IEEE infinities: don't build with fast-math).
inline double kneeSatInv (double z, double n, double invN) noexcept   // invN = 1 / n
{
    const double t = std::exp2 (n * std::log2 (std::abs (z)));   // |z|^n
    return z * std::exp2 (-invN * std::log2 (1.0 + t));
}
inline double kneeSat (double z, double n) noexcept { return kneeSatInv (z, n, 1.0 / n); }
// the knee and its slope at z together (they share 1 + |z|^n): slope = (1 + |z|^n)^(-1/n - 1)
inline void kneeSatSlope (double z, double n, double& sat, double& slope) noexcept
{
    const double q = 1.0 + std::exp2 (n * std::log2 (std::abs (z)));
    const double r = std::exp2 (-std::log2 (q) / n);   // q^(-1/n)
    sat = z * r;
    slope = r / q;
}
inline double kneeSlope (double z, double n) noexcept { double sat, slope; kneeSatSlope (z, n, sat, slope); return slope; }

// Crystal Drive: a smooth diode-style soft clip, c * knee(x / c), with a lower ceiling on the
// positive half (mismatched diodes), so it adds H2 as well as H3. That polarity adds to the Cashmere's
// own H2 (the other one cancelled up to 3.5 dB of it at Both 30). Set by hand
// to be subtle at first and more pronounced as more gain is driven into it.
// The ceiling sits near +25.5 dBu (0 dBFS = +24 dBu at the neutral calibration): transparent below about
// -12 dBFS, subtle at -6, about 1 dB of compression at 0, about 4 dB at +6 (Cashmere off, DRIVE 25).
// The DRIVE knob moves the ceiling 0.4 dB per step (cashmereVoicing): DRIVE 0 shifts all of this 10 dB
// up (nearly clean), DRIVE 30 2 dB down.
// (constants kZenerCeil / kZenerKnee / kZenerAsym: next to the Voicing)
inline double zenerClip (double x, double ceil) noexcept
{
    // c * knee(x / c) with knee n = 3: z / cbrt(1 + |z|^3) (cbrt is several times cheaper than pow)
    const double c = x < 0.0 ? ceil : ceil * (1.0 - kZenerAsym);
    const double z = x / c, a = std::abs (z);
    return x / std::cbrt (1.0 + a * a * a);
}

// ---------------------------------------------------------------------------
// Linear-phase high-pass on Red's nonlinear difference only. Four equal
// moving averages give a symmetric low-pass with a sinc^4 response. Subtract
// it from the centre tap so the high-pass adds no relative phase rotation.
// The period is rounded at the host rate to share one delay across factors.
class RedHighPassSection
{
    struct Frame { double x[4] {}; };
    std::vector<Frame> ring;
    std::vector<double> centre;
    Frame sum, fresh;
    size_t pos = 0, read = 0;
    double scale = 0;
public:
    static int delay (double rate) noexcept
    {
        return 2 * juce::jmax (1, juce::roundToInt (rate / 2000.0));
    }

    void prepare (double rate, int factor)
    {
        const auto d = (size_t) (delay (rate) * factor);
        ring.resize (d / 2 + 1);
        centre.resize (d);
        scale = 1.0 / (double) ring.size();
        reset();
    }

    void reset() noexcept
    {
        std::fill (ring.begin(), ring.end(), Frame {});
        std::fill (centre.begin(), centre.end(), 0.0);
        pos = read = 0;
        sum = fresh = {};
    }

    double process (double x) noexcept
    {
        const double delayed = centre[read];
        centre[read] = x;
        if (++read == centre.size()) read = 0;
        auto& old = ring[pos];
        for (int i = 0; i < 4; ++i)
        {
            sum.x[i] += x - old.x[i];
            fresh.x[i] += x;
            old.x[i] = x;
            x = sum.x[i] * scale;
        }
        // Periodically replace the sliding sums with exact-window sums to
        // bound roundoff on long sessions without a burst of work.
        if (++pos == ring.size()) { pos = 0; sum = fresh; fresh = {}; }
        return delayed - x;
    }
};

// Cascade two matched sections for a 24 dB/octave low-frequency slope.
// Their wider individual passbands keep the combined corner near 1 kHz.
class RedResidualFilter
{
    std::array<RedHighPassSection, 2> sections;
    // The protected path uses the post-Zener subsonic guard as its only
    // output high-pass. Keep the old group delay for alignment with Blue.
    std::vector<double> alignment;
    size_t head = 0;
public:
    static int delay (double rate) noexcept { return 2 * RedHighPassSection::delay (rate); }
    void prepare (double rate, int factor, bool wide = false)
    {
        alignment.assign (wide ? size_t (delay (rate) * factor) : 0, 0.0);
        head = 0;
        if (!wide) for (auto& section : sections) section.prepare (rate, factor);
    }
    void reset() noexcept
    {
        head = 0;
        std::fill (alignment.begin(), alignment.end(), 0.0);
        for (auto& section : sections) section.reset();
    }
    double process (double x) noexcept
    {
        if (alignment.empty()) return sections[1].process (sections[0].process (x));
        const double delayed = alignment[head];
        alignment[head] = x;
        if (++head == alignment.size()) head = 0;
        return delayed;
    }
};

// One complete processing path at one oversampling factor. CashmereEngine (below) keeps one per factor.
class CashmereStage
{
public:
    static constexpr int kMaxChannels = 2;
    static constexpr double kEmphHf = 2500.0, kEmphLf = 200.0, kCoreFc = 20.0;

    // oversampling index: 0 = 2x, 1 = 4x, 2 = 8x (linear-phase FIR half-band filters)
    void prepare (double sampleRate, int maxBlock, int numChannels, int oversamplingIndex)
    {
        fs = sampleRate;
        channels = juce::jlimit (1, kMaxChannels, numChannels);
        osIndex = juce::jlimit (0, 2, oversamplingIndex);
        osFs = fs * std::pow (2.0, (double) (osIndex + 1));
        oversampler = std::make_unique<juce::dsp::Oversampling<float>> (
            (size_t) channels, (size_t) (osIndex + 1),
            juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
        oversampler->initProcessing ((size_t) maxBlock);
        feedbackRates.prepare (osFs, filterRed);
        detector.prepare (osFs, filterRed);
        // Integrate the transformer error in its own voltage domain.
        returnRates.fast = -std::expm1 (-2 * kPi * (filterRed ? 6000.0 : 1250.0) / osFs);
        returnRates.slow = -std::expm1 (-2 * kPi * (filterRed ? 700.0 : 24.0) / osFs);
        for (auto& a : air) a.prepare (osFs);
        stageMix.reset (osFs, 0.02);
        if (filterRed)
            for (auto& hp : redHighPass) hp.prepare (fs, 2 << osIndex, wideRedOutput);
        for (auto& r : resid) r.assign ((size_t) juce::jmax (1, maxBlock), 0.0f);
        for (auto& r : clean) r.assign ((size_t) juce::jmax (1, maxBlock), 0.0f);
        reset();
    }
    void release() { oversampler.reset(); }

    // Analysis (the Harmonics drawer): when on, process() also leaves, per channel, what the
    // nonlinear stages changed: the signal before the 20 kHz limit minus the tone-tilted input
    // (emphasis and de-emphasis cancel, and the knee, core, even term, hysteresis and Zener are
    // all identity when linear), through its own 20 kHz limit, DC block and level match. By
    // linearity that is exactly the output minus a clean twin of this path; that clean twin is then
    // the output minus the residual (same samples, same timing). Both are band-limited below
    // 20 kHz, so they are decimated by keeping every factor-th sample. Off = no cost.
    bool analysis = false;
    const float* getResidual (int c) const noexcept { return resid[(size_t) juce::jlimit (0, kMaxChannels - 1, c)].data(); }
    const float* getClean (int c) const noexcept { return clean[(size_t) juce::jlimit (0, kMaxChannels - 1, c)].data(); }

    // Extra delay on the output, so every factor shares one latency and that latency is a whole
    // number of samples (CashmereEngine). Whole samples go through a ring buffer, the fraction (kept in
    // 0.5..1.5, where it is accurate) through a first-order Thiran allpass: flat level, exact delay
    // at low frequencies. Allocates: prepare time only.
    void setOutputDelay (double samples)
    {
        if (samples < 0.5) { pad = 0; frac = 0.0; }
        else { pad = (int) std::floor (samples - 0.5); frac = samples - pad; }
        thiranA = frac > 0.0 ? (1.0 - frac) / (1.0 + frac) : 0.0;
        for (auto& b : padBuf) b.assign ((size_t) pad, 0.0f);
        padPos = 0;
        for (auto& t : thiranState) t = { 0.0, 0.0 };
    }

    void reset()
    {
        if (oversampler) oversampler->reset();
        if (filterRed) for (auto& hp : redHighPass) hp.reset();
        for (auto& b : padBuf) std::fill (b.begin(), b.end(), 0.0f);
        padPos = 0;
        for (auto& t : thiranState) t = { 0.0, 0.0 };
        for (auto& c : ch) c = Channel{};   // also forces the 20 kHz filter to be re-designed
        cur = target; loopGain = targetLoopGain;
        for (auto& a : air) a.reset();
        airNow = target.airSeconds;
        detector.reset (programTarget());
        stageMix.setCurrentAndTargetValue (stageMixTarget());
        snapOptions();
        updateFilters();
    }

    void setVoicing (const Voicing& v) noexcept { target = v; }
    void snapToTarget() noexcept { cur = target; detector.nominal = programTarget(); loopGain = targetLoopGain; stageMix.setCurrentAndTargetValue (stageMixTarget()); snapOptions(); updateFilters(); }

    // Channel tolerance: fixed small differences between the two channels, like two real units'
    // components (drive, bias, core and even-term strength), so a centred source picks up a
    // little width. Glides in and out with the voicing.
    // Correlate the drive and core tolerances so the two bass contributions
    // reinforce each other. The direct path remains common to both channels.
    static constexpr double kTol[2][4] { { 1.02, 1.04, 1.025, 1.03 }, { 0.98, 0.96, 0.975, 0.97 } };
    void setChannelTolerance (bool on) noexcept { tolOn = on; }
    // Bias memory: loud bass charges a slow "coupling capacitor" that holds back the Class-A bias
    // and the even-order flux term (the two sources of 2nd harmonic) for about a second
    // afterwards.
    static constexpr double kMemDepth = 4.5;
    void setBiasMemory (bool on) noexcept { memOn = on; }
    void setApplyVoicingGain (bool b) noexcept { applyVoicingGain = b; }

    // Pick up where another path (another factor) is: its glide position and the slow states,
    // which don't depend on the sample rate (envelopes, flux, hysteresis, DC estimate). Call
    // after reset(): the filters and the oversampler still start empty, so CashmereEngine runs this
    // path unheard for a while before fading it in.
    void adoptStateFrom (const CashmereStage& o) noexcept
    {
        stageMix.setCurrentAndTargetValue (o.stageMix.getCurrentValue());
        detector.adopt (o.detector);
        loopGain = o.loopGain; targetLoopGain = o.targetLoopGain;
        airNow = o.airNow;
        target = o.target; cur = o.cur; applyVoicingGain = o.applyVoicingGain; limit20k = o.limit20k;
        tolOn = o.tolOn; memOn = o.memOn; memAmt = o.memAmt;
        for (size_t c = 0; c < (size_t) kMaxChannels; ++c)
            for (int j = 0; j < 4; ++j) ch[c].tol[j] = o.ch[c].tol[j];
        updateFilters();
        for (size_t c = 0; c < (size_t) kMaxChannels; ++c)
        {
            auto& s = ch[c];
            const auto& t = o.ch[c];
            s.correction = t.correction;
            s.transformerError = t.transformerError;
            s.env = t.env; s.ledEnv = t.ledEnv; s.evenLp = t.evenLp;
            for (int j = 0; j < 4; ++j) s.tol[j] = t.tol[j];
            s.mem1 = t.mem1; s.mem2 = t.mem2; s.memScale = t.memScale;
            s.biasKnee = t.biasKnee;
            s.biasNorm = t.biasNorm;
            s.hLp = t.hLp; s.hPrev = t.hPrev; s.hPhiR = t.hPhiR; s.hQR = t.hQR; s.hQ = t.hQ; s.hDir = t.hDir;
            s.core.setFlux (t.core.lp, cur.core * s.tol[2]);
            s.core.coreColour = t.core.coreColour;
            s.slowFlux = t.slowFlux;
            s.branch = t.branch;
            // DC blocker: this path's signal starts from silence, so take over only the DC estimate
            s.dcX = 0.0;
            s.dcY = t.dcY - t.dcX;
        }
    }

    // oversampling filters + the 20 kHz limit + the output pad (fractional)
    double getLatencySamples() const
    {
        const double osLat = oversampler ? (double) oversampler->getLatencyInSamples() : 0.0;
        return osLat + (limit20k ? ch[0].band.delaySeconds * fs : 0.0) + pad + frac;
    }

    float getDriveLed (int c) const noexcept { return driveLed[(size_t) juce::jlimit (0, 1, c)].load(); }

    bool residualOnly = false, filterRed = false, wideRedOutput = false;
    std::array<AirSteepening, kMaxChannels> air;
    double airNow = 0;
    std::array<RedResidualFilter, kMaxChannels> redHighPass;
    double driveSpread = 1.0;
    FeedbackRates feedbackRates, returnRates;
    ProgramFeedback detector;
    double programTarget() const noexcept
    {
        return residualOnly ? target.programReturns[filterRed ? 0u : 1u] : 0.0;
    }
    bool shapedFeedback = false;
    double loopGain = 0, targetLoopGain = 0;
    size_t solverFailures = 0; // read offline only
    double stageMixTarget() const noexcept
    {
        if (! stageEnabled) return 0.0;
        return residualOnly && ! filterRed ? target.blueMix : 1.0;
    }

    bool stageEnabled = true;
    juce::SmoothedValue<double> stageMix;
    // Clear only nonlinear memories after Cashmere Off fades out. Keep the tone,
    // Zener, output filter and DC states continuous across switches.
    void clearTransformer()
    {
        for (auto& s : ch)
        {
            s.emLo.reset(); s.emHi.reset(); s.deLo.reset(); s.deHi.reset();
            s.core.reset();
            s.transformerError = {};
            s.env = s.ledEnv = s.kneePrev = s.evenLp = 0;
            s.mem1 = s.mem2 = s.slowFlux = 0;
            s.memScale = 1;
            s.hLp = s.hPrev = s.hPhiR = s.hQ = s.branch = 0;
            s.hDir = 1;
        }
        updateFilters();
    }
    juce::dsp::AudioBlock<float> processUp (juce::dsp::AudioBlock<float>& block, const juce::dsp::AudioBlock<float>* added = nullptr,
                                             const double* lift = nullptr, const double* airShare = nullptr)
    {
        const bool fadingOut = ! residualOnly && ! stageEnabled && stageMix.getCurrentValue() > 0;
        stageMix.setTargetValue (stageMixTarget());
        auto& os = *oversampler;
        auto up = os.processSamplesUp (block);
        const int n = (int) up.getNumSamples();
        const int nc = juce::jmin ((int) up.getNumChannels(), channels);

        constexpr int kSub = 32;
        const double fullStep = 1.0 - std::exp (-(double) kSub / (0.03 * osFs)); // ~30 ms glide

        for (int start = 0; start < n; start += kSub)
        {
            const int len = juce::jmin (kSub, n - start);
            const double a = len == kSub ? fullStep : 1.0 - std::exp (-(double) len / (0.03 * osFs));
            loopGain += a * (targetLoopGain - loopGain);
            const bool optionsMoving = glideOptions (a);
            if (! same (cur, target))
            {
                for (int i = 0; i < Voicing::kNum; ++i)
                    cur[i] += a * (target[i] - cur[i]);
                updateFilters();
            }
            else if (optionsMoving)
                updateFilters();
            updateMemoryScales();
            double depth[kSub], mix[kSub], unlift[kSub];
            // Depth: raise Red's input (both channels alike) here and undo it on the residual below.
            double airHalf[kSub];
            const double airWas = airNow;
            airNow += a * (target.airSeconds - airNow);
            if (lift != nullptr)
            {
                const int factor = 2 << osIndex;
                for (int i = 0; i < len; ++i)
                {
                    const int k = (start + i) / factor;
                    const double g = lift[k] + (lift[k+1] - lift[k]) * ((start + i) % factor + 1) / factor;
                    unlift[i] = 1.0 / g;
                    const double share = airShare[k] + (airShare[k+1] - airShare[k]) * ((start + i) % factor + 1) / factor;
                    airHalf[i] = 0.5 * share * (airWas + (airNow - airWas) * (i + 1) / len);
                    for (int c = 0; c < nc; ++c)
                    {
                        auto& v = up.getChannelPointer ((size_t) c)[start + i];
                        v = (float) (v * g);
                    }
                }
            }
            const double nominal = programTarget();
            if (nominal > 0.0)
            {
                const auto* left = up.getChannelPointer (0) + start;
                const auto* right = nc > 1 ? up.getChannelPointer (1) + start : left;
                for (int i = 0; i < len; ++i)
                {
                    const double l = left[i], r = right[i];
                    depth[i] = detector.process (0.5 * (l*l + r*r), nominal);
                }
            }
            else
                std::fill_n (depth, len, cur.transformerReturn);
            for (int i = 0; i < len; ++i) mix[i] = stageMix.getNextValue();
            if (residualOnly)
            {
                // Sample by sample across the channels: each sample waits for the feedback of the one before,
                // so the processor can work on left and right at the same time.
                float* d[kMaxChannels] {};
                for (int c = 0; c < nc; ++c) d[c] = up.getChannelPointer ((size_t) c) + start;
                for (int i = 0; i < len; ++i)
                    for (int c = 0; c < nc; ++c)
                    {
                        auto& s = ch[(size_t) c];
                        const double u = s.tiltLo.process (s.tiltHi.process ((double) d[c][i]));
                        double difference = saturate (s, u, depth[i]) - u;
                        if (lift != nullptr)
                            difference = (difference + air[(size_t) c].process (u, airHalf[i], osFs)) * unlift[i];
                        // Fade after the filter so that its tail also reaches zero
                        // before this branch is suspended.
                        d[c][i] = (float) (mix[i] * (filterRed ? redHighPass[(size_t) c].process (difference) : difference));
                    }
            }
            else if (! analysis)
            {
                float* d[kMaxChannels] {};
                const float* delta[kMaxChannels] {};
                for (int c = 0; c < nc; ++c)
                {
                    d[c] = up.getChannelPointer ((size_t) c) + start;
                    if (added) delta[c] = added->getChannelPointer ((size_t) c) + start;
                }
                for (int i = 0; i < len; ++i)
                    for (int c = 0; c < nc; ++c)
                        d[c][i] = (float) processSample (ch[(size_t) c], (double) d[c][i], mix[i], delta[c] ? delta[c][i] : 0.0);
            }
            else for (int c = 0; c < nc; ++c)
            {
                float* d = up.getChannelPointer ((size_t) c) + start;
                auto& s = ch[(size_t) c];
                const auto* delta = added ? added->getChannelPointer ((size_t) c) + start : nullptr;
                {
                    if (s.aBand.designedFs != osFs) s.aBand.design (osFs);   // switched on since the last update
                    const int factor = 1 << (osIndex + 1);
                    float* r = resid[(size_t) c].data();
                    float* cl = clean[(size_t) c].data();
                    const int rn = (int) resid[(size_t) c].size();
                    for (int i = 0; i < len; ++i)
                    {
                        const double y = processSample (s, (double) d[i], mix[i], delta ? delta[i] : 0.0);
                        d[i] = (float) y;
                        const int k = start + i;
                        if ((k + 1) % factor == 0 && k / factor < rn)
                        {
                            r[k / factor] = (float) s.resid;
                            cl[k / factor] = (float) (y - s.resid);
                        }
                    }
                }
            }
        }

        for (int c = 0; c < nc; ++c)
            driveLed[(size_t) c].store ((float) juce::jlimit (0.0, 1.0, (ch[(size_t) c].ledEnv - 0.35) / 0.4));
        if (fadingOut && ! stageMix.isSmoothing()) clearTransformer();
        return up;
    }

    void finish (juce::dsp::AudioBlock<float>& block)
    {
        const int nc = (int) block.getNumChannels();
        oversampler->processSamplesDown (block);

        if (frac > 0.0)
            for (int c = 0; c < nc; ++c)
            {
                float* y = block.getChannelPointer ((size_t) c);
                auto& [x1, y1] = thiranState[(size_t) c];
                for (int i = 0, nOut = (int) block.getNumSamples(); i < nOut; ++i)
                {
                    const double x = y[i], out = thiranA * (x - y1) + x1;
                    x1 = x; y1 = out;
                    y[i] = (float) out;
                }
            }
        if (pad > 0)
        {
            const int nOut = (int) block.getNumSamples();
            for (int c = 0; c < nc; ++c)
            {
                float* y = block.getChannelPointer ((size_t) c);
                float* b = padBuf[(size_t) c].data();
                int pos = padPos;
                for (int i = 0; i < nOut; ++i)
                {
                    const float v = b[pos];
                    b[pos] = y[i];
                    y[i] = v;
                    if (++pos == pad) pos = 0;
                }
            }
            padPos = (padPos + nOut) % pad;
        }

    }

private:
    struct Channel
    {
        Biquad tiltLo, tiltHi, emLo, emHi, deLo, deHi;
        Elliptic20k band;        // keeps everything the wet path outputs below 20 kHz
        Elliptic20k aBand;       // the same, for the analysis residual
        double aDcX = 0, aDcY = 0, resid = 0;
        ColourFeedback correction, transformerError;
        TransformerCore core;
        double env = 0, ledEnv = 0, dcX = 0, dcY = 0, evenLp = 0, kneePrev = 0, zenerPrev = 0;
        double tol[4] { 1, 1, 1, 1 };       // channel tolerance now: drive, bias, core, even multipliers
        double biasNorm = 1, biasKnee = 0;  // knee normalisation for this channel's static bias
        double mem1 = 0, mem2 = 0;          // bias memory detector (two stages)
        double slowFlux = 0, slowStep = 0, branch = 0, loopLeak = 0;
        double memScale = 1;                // what the memory leaves of the even term and Class-A bias
        double hLp = 0, hPrev = 0, hPhiR = 0, hQR = 0, hQ = 0; int hDir = 1;
    };

    static bool same (const Voicing& a, const Voicing& b) noexcept
    {
        for (int i = 0; i < Voicing::kNum; ++i)
            if (std::abs (a[i] - b[i]) > 1.0e-7) return false;
        return true;
    }

    double tolTarget (size_t c, int j) const noexcept
    {
        if (! tolOn) return 1.0;
        const double nominal = kTol[c & 1][j];
        return j == 0 ? 1.0 + driveSpread * (nominal - 1.0) : nominal;
    }
    void snapOptions() noexcept
    {
        for (size_t c = 0; c < (size_t) kMaxChannels; ++c)
            for (int j = 0; j < 4; ++j) ch[c].tol[j] = tolTarget (c, j);
        memAmt = memOn ? 1.0 : 0.0;
    }
    // glides the options towards their targets; true while they're still moving
    bool glideOptions (double a) noexcept
    {
        bool moving = false;
        for (size_t c = 0; c < (size_t) kMaxChannels; ++c)
            for (int j = 0; j < 4; ++j)
            {
                const double t = tolTarget (c, j), d = t - ch[c].tol[j];
                if (std::abs (d) > 1.0e-9) { ch[c].tol[j] = std::abs (d) < 1.0e-6 ? t : ch[c].tol[j] + a * d; moving = true; }
            }
        const double mt = memOn ? 1.0 : 0.0, md = mt - memAmt;
        if (std::abs (md) > 1.0e-9) { memAmt = std::abs (md) < 1.0e-6 ? mt : memAmt + a * md; moving = true; }
        return moving;
    }

    // Bias memory, per sub-block (it moves over hundreds of ms): the share of the even term and
    // of the Class-A static bias that's left, and the knee normalisation for that bias.
    void updateMemoryScales() noexcept
    {
        for (auto& c : ch)
        {
            // Two recovery speeds. Bound sustained suppression at 6 dB of bias
            // reduction so long bass notes cannot extinguish the even harmonics.
            const double charge = kMemDepth * (0.65 * c.mem2 + 0.35 * c.slowFlux);
            const double sc = 1.0 - 0.5 * memAmt * charge / (1.0 + charge);
            if (std::abs (sc - c.memScale) > 1.0e-6)
            {
                c.memScale = sc;
                const double b = cur.bias * c.tol[1] * sc;
                double sl;
                kneeSatSlope (b, cur.knee, c.biasKnee, sl);
                c.biasNorm = 1.0 / sl;
            }
        }
    }

    void updateFilters() noexcept
    {
        if (osFs <= 0) return;
        for (auto& c : ch)
        {
            c.tiltHi.setShelf (osFs, cur.tiltHf, cur.tiltH, true);
            c.tiltLo.setShelf (osFs, cur.tiltLf, cur.tiltL, false);
            c.band.design (osFs);
            if (analysis) c.aBand.design (osFs);
            c.emHi.setShelf (osFs, kEmphHf, cur.emphH, true);
            c.emLo.setShelf (osFs, kEmphLf, cur.emphL, false);
            c.deHi.setInverseOf (c.emHi);
            c.deLo.setInverseOf (c.emLo);
            c.core.setCorner (osFs, kCoreFc);
            // Tolerance glides to unity in Mono. Vary only nonlinear colour and
            // recovery, keeping the direct stereo path sample-aligned.
            c.core.colourStep = 1.0 - std::exp (-2.0 * kPi * 520.0 * c.tol[2] / osFs);
            c.slowStep = 1.0 - std::exp (-1.0 / (0.72 * c.tol[1] * osFs));
            c.loopLeak = std::exp (-1.0 / (0.18 * c.tol[3] * osFs));
        }
        for (auto& c : ch)
        {
            const double b = cur.bias * c.tol[1] * c.memScale;
            double sl;
            kneeSatSlope (b, cur.knee, c.biasKnee, sl);
            c.biasNorm = 1.0 / sl;
        }
        memAtt = 1.0 - std::exp (-1.0 / (0.010 * osFs));
        memRel = 1.0 - std::exp (-1.0 / (0.200 * osFs));
        memLp  = 1.0 - std::exp (-1.0 / (0.250 * osFs));
        envAtt = 1.0 - std::exp (-1.0 / (0.004 * osFs));
        envRel = 1.0 - std::exp (-1.0 / (0.090 * osFs));
        ledRel = 1.0 - std::exp (-1.0 / (0.250 * osFs));
        dcR = std::exp (-2.0 * kPi * 2.5 / osFs);
        evenRho = std::exp (-2.0 * kPi * juce::jlimit (2.0, 2000.0, cur.evenFc) / osFs);
        hystRho = std::exp (-2.0 * kPi * juce::jlimit (2.0, 4000.0, cur.hystFc) / osFs);
        hystLeak = std::exp (-1.0 / (0.3 * osFs));
        voicingGain = applyVoicingGain ? std::pow (10.0, cur.gainDb / 20.0) : 1.0;
    }

    inline double saturate (Channel& s, double u, double depth) noexcept
    {
        // Return only the transformer error from the preceding interval.
        // Keep the loop before emphasis and outside FIR delays and Zener.
        // Bound the injected signal during overload, including large flux reversals.
        if (depth > 0.0)
        {
            const double e = s.transformerError.correction();
            u -= depth * e / std::sqrt (1.0 + 64.0 * e * e);
        }
        // 2. emphasis
        u = s.emLo.process (s.emHi.process (u));
        // 3. Class-A knee with program-dependent bias
        const double au = std::abs (u);
        s.env += (au > s.env ? envAtt : envRel) * (au - s.env);
        const double k = juce::jmax (cur.drive, 1.0e-4) * s.tol[0];
        double b, norm, kb;
        const bool direct = shapedFeedback || loopGain == 0.0;   // no solver: the knees go through FastMath.h
        if (std::abs (cur.biasEnv) > 1.0e-6)
        {
            // biasEnv > 0: the asymmetry grows with level; < 0: it shrinks (never changing sign),
            // so the 2nd harmonic levels off at high level
            const double e = s.env * k;
            b = (cur.biasEnv > 0.0 ? cur.bias + cur.biasEnv * e : cur.bias / (1.0 - cur.biasEnv * e)) * s.tol[1] * s.memScale;
            double q, r;
            fast::knee (b, cur.knee, 1.0 / cur.knee, q, r);
            kb = b * r;
            norm = q / (k * r);
        }
        else
        {
            b = cur.bias * s.tol[1] * s.memScale;
            norm = s.biasNorm / k;
            kb = s.biasKnee;   // static bias: computed once per filter update
        }
        const double invN = 1.0 / cur.knee;
        // Bound loop sensitivity even with strong dynamic bias: k*norm
        // is the maximum normalized knee slope. Hold the state constant
        // through both quadrature nodes and advance once per OS sample.
        const double correction = shapedFeedback
            ? loopGain * s.correction.correction() / std::max (1.0, k * norm) : 0.0;
        // Close the static transfer first. ADAA then integrates the same
        // closed transfer at each quadrature point. No trial advances state.
        auto knee = [&] (double x) noexcept
        {
            const auto solution = solveKneeFeedback (x, loopGain, [&] (double input) noexcept
            {
                double value, slope;
                kneeSatSlope (k * input + b, cur.knee, value, slope);
                return KneePoint { (value - kb) * norm, slope * k * norm };
            });
            if (! solution.converged) ++solverFailures;
            return solution.value;
        };
        double v;
        if (direct)
        {
            // The same two points as the ADAA below (or twice the input itself), both at once.
            const double m = adaa ? 0.5 * (s.kneePrev + u) : u, h = adaa ? 0.28867513459481287 * (u - s.kneePrev) : 0.0;
            const double centre = k * (m - correction) + b;
            const fast::V z { centre + k * h, centre - k * h };
            fast::V q, r;
            fast::knee (z, cur.knee, invN, q, r);
            v = u - m + (0.5 * (z[0] * r[0] + z[1] * r[1]) - kb) * norm;
        }
        else if (adaa)
        {
            // ADAA on the distortion only: v = u + mean of (knee(x) - x) over the straight line
            // from the previous input to this one (2-point Gauss-Legendre, exact for cubics).
            // The clean part passes untouched, so the frequency response and latency don't change.
            const double m = 0.5 * (s.kneePrev + u), h = 0.28867513459481287 * (u - s.kneePrev);
            v = u - m + 0.5 * (knee (m + h) + knee (m - h));
        }
        else
            v = knee (u);
        if (shapedFeedback) s.correction.integrate (v - u, feedbackRates);
        s.kneePrev = u;
        s.ledEnv += (k * au > s.ledEnv ? envAtt : ledRel) * (k * au - s.ledEnv);
        // 4. de-emphasis
        double y = s.deLo.process (s.deHi.process (v));
        // 5. transformer core, plus its even-order term: s*(sqrt(phi^2+s^2)-s) is
        //    phi^2/2 for small flux (2nd harmonic rising 6 dB per 6 dB, falling
        //    12 dB/oct above evenFc) and s*|phi| for large flux (constant ratio).
        const double transformerInput = y;
        s.evenLp = evenRho * s.evenLp + (1.0 - evenRho) * y;
        s.hLp = hystRho * s.hLp + (1.0 - hystRho) * y;
        y = s.core.process (y, cur.core * s.tol[2]);
        //    Bias memory detector: flux energy (relative to evenSat) charges a fast-attack,
        //    0.2 s release detector, smoothed again over 0.25 s. updateMemoryScales() divides
        //    the even term and the Class-A bias by 1 + depth * that.
        {
            const double es = juce::jmax (cur.evenSat, 1.0e-4);
            const double e = (s.evenLp * s.evenLp) / (es * es);
            s.mem1 += (e > s.mem1 ? memAtt : memRel) * (e - s.mem1);
            s.mem2 += memLp * (s.mem1 - s.mem2);
            s.slowFlux += s.slowStep * (s.mem1 - s.slowFlux);
        }
        if (cur.even != 0.0)
        {
            const double es = juce::jmax (cur.evenSat, 1.0e-4);
            const double strength = cur.even * s.tol[3] * s.memScale;
            y += strength * es * (std::sqrt (s.evenLp * s.evenLp + es * es) - es);
        }
        //    Hysteresis: on each branch q = qR + dir * h * w * (sqrt(w^2 + u^2) - w),
        //    u = flux travelled since the last reversal. Small swings give the
        //    Rayleigh loop (h * u^2 / 2); large ones a loop of fixed size. The
        //    branch offset leaks away slowly (0.3 s) so minor loops can't drift.
        // Accumulate incremental motion around each reversal. Leakage applies
        // to the complete loop, including the last branch held during silence.
        const double delta = s.hLp - s.hPrev;
        const int direction = delta > 0.0 ? 1 : (delta < 0.0 ? -1 : s.hDir);
        if (direction != s.hDir)
        {
            s.hPhiR = s.hPrev;
            s.hDir = direction;
            s.branch = 0;
        }
        const double width = juce::jmax (cur.hystW, 1.0e-5);
        const double travel = s.hLp - s.hPhiR;
        const double branch = direction * width * (std::sqrt (width * width + travel * travel) - width);
        s.hQ = s.loopLeak * s.hQ + (branch - s.branch);
        s.branch = branch;
        y += cur.hyst * s.hQ * s.tol[3];
        if (depth > 0.0) s.transformerError.integrate (y - transformerInput, returnRates);
        s.hPrev = s.hLp;
        return y;
    }

    inline double processSample (Channel& s, double x, double mix, double added) noexcept
    {
        const double u0 = s.tiltLo.process (s.tiltHi.process (x));
        // Only Cashmere Off has a full-band transformer. During a mode switch
        // crossfade its correction, never the clean signal.
        double y = u0;
        if (mix > 0.0)
        {
            const double wet = saturate (s, u0, 0.0);
            y = mix == 1.0 ? wet : u0 + mix * (wet - u0);
        }
        y += added;
        // 6. Zener soft clip
        const double yz = y;   // Zener input (ADAA remembers it)
        if (cur.zener > 1.0e-4)
        {
            auto clip = [&] (double x) { return zenerClip (x, cur.zenerThr) - x; };
            if (adaa)
            {
                const double m = 0.5 * (s.zenerPrev + yz), h = 0.28867513459481287 * (yz - s.zenerPrev);
                y += cur.zener * 0.5 * (clip (m + h) + clip (m - h));
            }
            else
                y += cur.zener * clip (yz);
        }
        s.zenerPrev = yz;
        // 7. Band limit: the whole wet signal is low-passed at 20 kHz, so no
        //    generated harmonic at or above 20 kHz reaches the output or the
        //    decimation filter. (Filtering only "output minus clean signal" was
        //    wrong: that difference also holds the fundamental's compression,
        //    and the filter's phase turned compression into gain above ~3 kHz.)
        if (analysis)
        {
            double r = y - u0;
            if (limit20k) r = s.aBand.process (r);
            const double ro = r - s.aDcX + dcR * s.aDcY;
            s.aDcX = r; s.aDcY = ro;
            s.resid = ro * voicingGain;
        }
        if (limit20k) y = s.band.process (y);
        // 8. DC block
        const double out = y - s.dcX + dcR * s.dcY;
        s.dcX = y; s.dcY = out;
        return out * voicingGain;
    }

    double fs = 48000.0, osFs = 384000.0;
    int channels = 2, osIndex = 2;
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampler;
    int pad = 0, padPos = 0;
    double frac = 0.0, thiranA = 0.0;
    std::array<std::vector<float>, kMaxChannels> padBuf;
    std::array<std::vector<float>, kMaxChannels> resid, clean;   // analysis residual and clean twin, base rate
    std::array<std::pair<double, double>, kMaxChannels> thiranState {};
    std::array<Channel, kMaxChannels> ch;
    std::array<std::atomic<float>, kMaxChannels> driveLed { 0.0f, 0.0f };

    Voicing target, cur;
    bool applyVoicingGain = false;
public:
    bool limit20k = true;
    bool adaa = false;   // antiderivative anti-aliasing on the knee and the Zener clip (CashmereEngine: 2x and 4x)
private:
    double voicingGain = 1.0;
    bool tolOn = false, memOn = false;
    double memAmt = 0.0;   // bias memory amount now (glides to memOn)
    double memAtt = 0.01, memRel = 0.0001, memLp = 0.0001;
    double envAtt = 0.01, envRel = 0.001, ledRel = 0.0001, dcR = 0.9999, evenRho = 0.9997, hystRho = 0.9997, hystLeak = 0.99999;
};

// ---------------------------------------------------------------------------
} // namespace lustre
#include "CashmereZones.h"
namespace lustre
{
//  The engine: one CashmerePath per oversampling factor (linear-phase FIR half-bands).
//  Path index = factor: 0 = 2x, 1 = 4x, 2 = 8x.
//  - Processing-rate cap: a factor whose rate would be above 384 kHz runs on the
//    largest one that isn't (88.2/96 kHz: 8x -> 4x; 176.4/192 kHz: all 2x; 2x is
//    the floor). 384 kHz is 48 kHz x 8, the rate the voicings are made for, so the cap
//    saves CPU without changing the sound. Paths above the cap aren't built.
//  - One latency, a whole number of samples: each path's output is delayed (whole
//    samples + a first-order Thiran allpass for the fraction) to one more than the
//    slowest path, rounded up (411 samples at 44.1 kHz, 441 at 48, 812 at 96, 1550 at 192).
//    Changing the factor never changes the latency, a crossfade between two paths
//    doesn't mix time-shifted copies (unpadded, that dipped 5 kHz by 13 dB mid-fade),
//    and the host's delay compensation is exact rather than rounded.
//  - Switching while playing: the new path is reset, takes over the
//    old one's slow states, runs unheard on the live input for 30 ms, then the two
//    outputs are crossfaded over 10 ms. A new request during the warm-up restarts or
//    cancels it; one during the fade waits for the fade to end. The fade weights are
//    kept so the processor can fade its dry delays the same way.
//  - ADAA on the 2x and 4x paths (see CashmerePath::adaa).
// ---------------------------------------------------------------------------
class CashmereEngine
{
public:
    static constexpr int kMaxChannels = CashmerePath::kMaxChannels, kNumPaths = 3;
    bool broaderRed = kBroaderRed;
    bool smoothRed = kSmoothRed; // set before prepare
    #if LUSTRE_FEEDBACK_MODE == 4
    bool protectSub = true;
    #else
    bool protectSub = false;
    #endif
    static constexpr double kMaxProcessingRate = 384000.0, kWarmUpSeconds = 0.03, kFadeSeconds = 0.01;

    // The oversampling index (0 = 2x, 1 = 4x, 2 = 8x) that 'choice' runs on at base rate 'rate'.
    static int effectiveIndex (double rate, int choice) noexcept
    {
        int i = juce::jlimit (0, 2, choice);
        while (i > 0 && rate * std::pow (2.0, (double) (i + 1)) > kMaxProcessingRate * 1.0001) --i;
        return i;
    }

    void prepare (double sampleRate, int maxBlock, int numChannels)
    {
        fs = sampleRate;
        channels = juce::jlimit (1, kMaxChannels, numChannels);
        const int maxFactor = effectiveIndex (fs, 2);
        guardDelay = 0;
        if (protectSub) for (auto& g : guards) guardDelay = g.prepare (fs);
        for (int i = 0; i < kNumPaths; ++i)
        {
            auto& p = paths[(size_t) i];
            p.limit20k = limit20k;
            p.protectSub = protectSub;
            p.broaderRed = broaderRed;
            p.smoothRed = smoothRed;
            p.adaa = adaa && factorOf (i) < 2;
            built[(size_t) i] = factorOf (i) <= maxFactor;
            if (built[(size_t) i]) { p.prepare (fs, maxBlock, channels, factorOf (i)); p.setOutputDelay (0.0); }
            else p.release();
        }
        {   // every path delayed to the same whole number
            const double target = std::ceil (rawLatency()) + 1.0;
            for (int i = 0; i < kNumPaths; ++i)
                if (built[(size_t) i])
                {
                    auto& p = paths[(size_t) i];
                    p.setOutputDelay (target - p.getLatencySamples());
                }
        }
        latency.store (guardDelay + std::ceil (rawLatency() - 1.0e-9));
        scratch.setSize (channels, maxBlock, false, false, true);
        residual.setSize (channels, maxBlock, false, true, false);
        cleanBuf.setSize (channels, maxBlock, false, true, false);
        weights.assign ((size_t) juce::jmax (1, maxBlock), 0.0f);
        current = wanted();
        incoming = lastFrom = lastTo = -1;
    }

    // Resets the path in use and drops any switch in progress.
    void reset()
    {
        if (built[(size_t) current]) paths[(size_t) current].reset();
        for (auto& g : guards) g.reset();
        incoming = lastFrom = lastTo = -1;
    }

    void setVoicing (const Voicing& v) noexcept { for (auto& p : paths) p.setVoicing (v); }
    void snapToTarget() noexcept { for (int i = 0; i < kNumPaths; ++i) if (built[(size_t) i]) paths[(size_t) i].snapToTarget(); }
    void setApplyVoicingGain (bool b) noexcept { for (auto& p : paths) p.setApplyVoicingGain (b); }
    void setChannelTolerance (bool on) noexcept { for (auto& p : paths) p.setChannelTolerance (on); }
    void setBiasMemory (bool on) noexcept { for (auto& p : paths) p.setBiasMemory (on); }

    // Oversampling choice (0 = 2x, 1 = 4x, 2 = 8x; the rate cap may lower it). force: switch
    // at once, resetting (prepare time, offline tools); otherwise process() warms up and fades.
    void setOversamplingIndex (int choice, bool force = false) { requestedFactor = juce::jlimit (0, 2, choice); if (force) snap(); }

    // Latency to report to the host: the same for every factor.
    double getLatencySamples() const { return guardDelay + rawLatency(); }
    bool isBuilt (int i) const noexcept { return built[(size_t) i]; }
    // Read after offline processing has stopped.
    size_t feedbackFailures() const noexcept
    {
        size_t n = 0;
        for (const auto& p : paths) n += p.feedbackFailures();
        return n;
    }
    // The whole-number latency set at prepare time (any thread).
    double getLatency() const noexcept { return latency.load(); }
    double getPathLatency (int i) const { return guardDelay + paths[(size_t) i].getLatencySamples(); }
    // For the synchronous measurement harness, never read across threads.
    double programGain (size_t colour) const noexcept { return paths[(size_t) current].programGain (colour); }
    int getCurrentPath() const noexcept { return current; }
    // Of the last process() call: the paths faded from and to (-1: no switch ran in it), and
    // the weight of 'to' for each sample.
    int lastFadeFrom() const noexcept { return lastFrom; }
    int lastFadeTo() const noexcept { return lastTo; }
    const float* lastFadeWeights() const noexcept { return weights.data(); }

    float getDriveLed (int c) const noexcept { return paths[(size_t) current].getDriveLed (c); }

    // Analysis for the Harmonics drawer (see CashmerePath::analysis): what the nonlinear stages changed
    // (residual) and the clean twin of the path (clean; residual + clean = the engine's output), per
    // channel, for the last process() block, faded between paths like the wet. Zeros while off.
    void setAnalysis (bool on) noexcept { analysis = on; }
    bool getAnalysis() const noexcept { return analysis; }
    const float* getResidual (int c) const noexcept { return residual.getReadPointer (juce::jlimit (0, juce::jmax (0, residual.getNumChannels() - 1), c)); }
    const float* getClean (int c) const noexcept { return cleanBuf.getReadPointer (juce::jlimit (0, juce::jmax (0, cleanBuf.getNumChannels() - 1), c)); }

    // Processes the block. A non-finite result (from a non-finite input, or a blow-up inside)
    // would stay in the filter states for good, so it resets every path and gives silence for
    // this block instead.
    void process (juce::dsp::AudioBlock<float>& block)
    {
        processPaths (block);
        const int n = (int) block.getNumSamples();
        for (size_t c = 0; c < block.getNumChannels(); ++c)
        {
            float* y = block.getChannelPointer (c);
            if (guardDelay)
            {
                auto* clean = cleanBuf.getWritePointer (int (c));
                auto* delta = residual.getWritePointer (int (c));
                for (int i = 0; i < n; ++i)
                {
                    if (!std::isfinite (y[i]) || !std::isfinite (clean[i])) { y[i] = NAN; break; }
                    guards[c].process (y[i], clean[i], delta[i]);
                }
            }
            for (int i = 0; i < n; ++i)
                if (! std::isfinite (y[i]))
                {
                    for (int p = 0; p < kNumPaths; ++p) if (built[(size_t) p]) paths[(size_t) p].reset();
                    for (auto& g : guards) g.reset();
                    incoming = lastFrom = lastTo = -1;
                    block.clear();
                    residual.clear();
                    cleanBuf.clear();
                    ++recoveries;
                    return;
                }
        }
    }
    int getRecoveries() const noexcept { return recoveries; }

    bool limit20k = true;
    // ADAA on the 2x and 4x paths; 8x stays as is.
    bool adaa = true;

private:
    static int factorOf (int i) noexcept { return i; }
    std::array<SubsonicGuard, kMaxChannels> guards;
    int guardDelay = 0;
    int wanted() const noexcept { return effectiveIndex (fs, requestedFactor); }
    double rawLatency() const
    {
        double l = 0.0;
        for (int i = 0; i < kNumPaths; ++i)
            if (built[(size_t) i]) l = juce::jmax (l, paths[(size_t) i].getLatencySamples());
        return l;
    }
    void snap()
    {
        if (! built[0]) { current = requestedFactor; return; }   // not prepared yet
        current = wanted();
        incoming = lastFrom = lastTo = -1;
        paths[(size_t) current].reset();
        for (auto& g : guards) g.reset();
    }

    void processPaths (juce::dsp::AudioBlock<float>& block)
    {
        const int n = (int) block.getNumSamples();
        const int nc = juce::jmin ((int) block.getNumChannels(), channels);
        for (int i = 0; i < kNumPaths; ++i)
        {
            paths[(size_t) i].limit20k = limit20k;
            paths[(size_t) i].adaa = adaa && factorOf (i) < 2;
            paths[(size_t) i].analysis = analysis;
        }
        lastFrom = lastTo = -1;
        const bool tap = (guardDelay || analysis) && n <= residual.getNumSamples();
        if (! tap && residualDirty) { residual.clear(); cleanBuf.clear(); residualDirty = false; }

        const int want = wanted();
        if (incoming < 0)    { if (want != current) begin (want); }
        else if (fadePos == 0) // still warming up
        {
            if (want == current) incoming = -1;
            else if (want != incoming) begin (want);
        }

        if (incoming < 0 || n > scratch.getNumSamples())
        {
            paths[(size_t) current].process (block);
            if (tap)
            {
                for (int c = 0; c < nc; ++c)
                {
                    residual.copyFrom (c, 0, paths[(size_t) current].getResidual (c), n);
                    cleanBuf.copyFrom (c, 0, paths[(size_t) current].getClean (c), n);
                }
                residualDirty = true;
            }
            return;
        }

        for (int c = 0; c < nc; ++c)
            scratch.copyFrom (c, 0, block.getChannelPointer ((size_t) c), n);
        juce::dsp::AudioBlock<float> in (scratch.getArrayOfWritePointers(), (size_t) nc, (size_t) n);
        paths[(size_t) incoming].process (in);
        paths[(size_t) current].process (block);

        lastFrom = current; lastTo = incoming;
        for (int i = 0; i < n; ++i)
        {
            if (warmLeft > 0) { --warmLeft; weights[(size_t) i] = 0.0f; continue; }
            fadePos = juce::jmin (fadePos + 1, fadeLen);
            weights[(size_t) i] = (float) fadePos / (float) fadeLen;
        }
        for (int c = 0; c < nc; ++c)
        {
            float* y = block.getChannelPointer ((size_t) c);
            const float* v = scratch.getReadPointer (c);
            for (int i = 0; i < n; ++i)
                y[i] += weights[(size_t) i] * (v[i] - y[i]);
        }
        if (tap)
        {
            for (int c = 0; c < nc; ++c)
            {
                const float* a = paths[(size_t) current].getResidual (c);
                const float* b = paths[(size_t) incoming].getResidual (c);
                float* r = residual.getWritePointer (c);
                for (int i = 0; i < n; ++i) r[i] = a[i] + weights[(size_t) i] * (b[i] - a[i]);
                const float* ca = paths[(size_t) current].getClean (c);
                const float* cb = paths[(size_t) incoming].getClean (c);
                float* cr = cleanBuf.getWritePointer (c);
                for (int i = 0; i < n; ++i) cr[i] = ca[i] + weights[(size_t) i] * (cb[i] - ca[i]);
            }
            residualDirty = true;
        }
        if (fadePos >= fadeLen) { current = incoming; incoming = -1; }
    }

    void begin (int to) noexcept
    {
        incoming = to;
        auto& p = paths[(size_t) to];
        p.reset();
        p.adoptStateFrom (paths[(size_t) current]);
        warmLeft = juce::roundToInt (kWarmUpSeconds * fs);
        fadeLen = juce::jmax (1, juce::roundToInt (kFadeSeconds * fs));
        fadePos = 0;
    }

    double fs = 48000.0;
    int channels = 2;
    int requestedFactor = 2, current = 2, incoming = -1;   // default 8x
    int warmLeft = 0, fadePos = 0, fadeLen = 1, lastFrom = -1, lastTo = -1, recoveries = 0;
    std::array<CashmerePath, kNumPaths> paths;
    std::array<bool, kNumPaths> built {};
    std::atomic<double> latency { 0.0 };
    juce::AudioBuffer<float> scratch, residual, cleanBuf;
    std::vector<float> weights;
    bool analysis = false, residualDirty = false;
};

} // namespace lustre
