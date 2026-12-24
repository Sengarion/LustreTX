// Maps the plugin's controls to a Voicing, using the tables in VoicingTables.h.
#pragma once

#include "CashmereEngine.h"
#include "VoicingTables.h"
#include <complex>

namespace lustre
{

namespace detail
{
    // interpolate in a "perceptual" domain: log for scale-like quantities
    inline Voicing toT (Voicing v)
    {
        v.drive = std::log (std::max (v.drive, 1e-6)); v.core = std::log (std::max (v.core, 1e-6));
        v.tiltHf = std::log (v.tiltHf); v.tiltLf = std::log (v.tiltLf);
        v.evenSat = std::log (std::max (v.evenSat, 1e-6)); v.evenFc = std::log (std::max (v.evenFc, 1.0));
        v.hystW = std::log (std::max (v.hystW, 1e-6)); v.hystFc = std::log (std::max (v.hystFc, 1.0));
        return v;
    }
    inline Voicing fromT (Voicing v)
    {
        v.drive = std::exp (v.drive); v.core = std::exp (v.core);
        v.tiltHf = std::exp (v.tiltHf); v.tiltLf = std::exp (v.tiltLf);
        v.evenSat = std::exp (v.evenSat); v.evenFc = std::exp (v.evenFc);
        v.hystW = std::exp (v.hystW); v.hystFc = std::exp (v.hystFc);
        v.knee = juce::jlimit (1.2, 10.0, v.knee);
        v.bias = juce::jlimit (0.0, 0.6, v.bias);
        v.biasEnv = juce::jlimit (0.0, 2.0, v.biasEnv);
        v.emphH = juce::jlimit (-6.0, 24.0, v.emphH);
        v.emphL = juce::jlimit (-6.0, 24.0, v.emphL);
        v.zener = juce::jlimit (0.0, 1.0, v.zener);
        return v;
    }
    inline Voicing op (const Voicing& a, const Voicing& b, double sa, double sb)
    {
        Voicing r;
        for (int i = 0; i < Voicing::kNum; ++i) r[i] = sa * a[i] + sb * b[i];
        return r;
    }

    // magnitude (dB) of an RBJ shelf at f, evaluated at a high internal rate
    inline double shelfDb (double f0, double g, bool high, double f)
    {
        Biquad b; const double fs = 384000.0;
        b.setShelf (fs, f0, g, high);
        const std::complex<double> z = std::polar (1.0, -2.0 * kPi * f / fs);
        const auto H = (b.b0 + b.b1 * z + b.b2 * z * z) / (1.0 + b.a1 * z + b.a2 * z * z);
        return 20.0 * std::log10 (std::abs (H));
    }

    // Keep 1 kHz at the same level, whatever the tone shelves do.
    inline void normalise (Voicing& v)
    {
        v.gainDb = -(shelfDb (v.tiltHf, v.tiltH, true, 1000.0) + shelfDb (v.tiltLf, v.tiltL, false, 1000.0));
    }

    // multilinear interpolation over an evenly spaced grid, in the "perceptual" domain
    struct Axis { int i; double f; };
    inline Axis axis (double x, int n) { x = juce::jlimit (0.0, 1.0, x) * (n - 1); const int i = juce::jmin (n - 2, (int) x); return { i, x - i }; }

    template <int A, int B>
    inline Voicing interp2 (const Voicing (&tab)[A][B], double x, double y)
    {
        const Axis a = axis (x, A), b = axis (y, B);
        Voicing acc = op (Voicing{}, Voicing{}, 0.0, 0.0);
        for (int i = 0; i < 2; ++i)
            for (int j = 0; j < 2; ++j)
            {
                const double w = (i ? a.f : 1 - a.f) * (j ? b.f : 1 - b.f);
                if (w > 0) acc = op (acc, toT (tab[a.i + i][b.i + j]), 1.0, w);
            }
        return fromT (acc);
    }
}

// The Cashmere section. The base settings in VoicingTables.h are shaped by hand below,
// by ear. Amounts run 0..1 here (0..30 on the panel); 'drive'
// has the parameter ID "harmonics". Both off = Cashmere off (the transformer only). Zener switches the
// soft clip (zenerClip in CashmereEngine.h); DRIVE also sets its ceiling.
// Tone: Red adds air, Blue adds weight, evenly along the knob up to these amounts at 30. Chosen by ear
// (3.3.0). DRIVE doesn't change the tone.
inline constexpr double kRedToneDb = 1.5, kRedToneHz = 8000.0, kBlueToneDb = 1.5, kBlueToneHz = 160.0;
// The transformer alone (Cashmere off, and what Red starts from) is made lighter in the sub-bass:
// scales on its even-order flux term (below ~80 Hz) and core (80 Hz up). LustreMeasure music.
inline constexpr double kTransformerEvenScale = 0.3, kTransformerCoreScale = 1.0;
// Each colour's zone (see cashmereVoicing): Red the high-mids and highs, Blue the lows and low-mids, Both both
inline constexpr double kRedAirDb = 5.0, kRedLowCutDb = 6.0, kRedDriveTrimDb = 2.0, kRedCoreCut = 0.9, kRedEvenCut = 1.0;
inline constexpr double kBlueWarmDb = 11.0, kBlueTopCutDb = 10.0, kBlueDriveTrimDb = 9.0, kBlueCoreAdd = 0.25, kBlueEvenAdd = -0.5;
inline constexpr double kBlueEvenFcAdd = 4.0, kBlueHyst = 2.5, kShiftReach = 2.0;

// Air, the second part of Depth: grows with the Red knob, next to what Red itself adds.
#ifndef LUSTRE_AIR_US
 #define LUSTRE_AIR_US 9.0
#endif
inline constexpr double kAirSeconds = LUSTRE_AIR_US * 1.0e-6, kAirPower = 1.8;

// Red adds 1.5 dB per five steps through 10, then 1 dB per five through 20.
// Applied inside the unity-slope knee, before the two colours meet Zener.
inline double redSensitivityDb (double amount) noexcept
{
    const double x = juce::jlimit (0.0, 1.0, amount);
    return std::min (3.0, 9.0 * x) + juce::jlimit (0.0, 2.0, 6.0 * x - 2.0);
}

// Early Red (3.1.0, 2026-12-23): Red added about 4.4 dB per step below 10 and 1.3 dB above, so its lower
// third was nearly silent. This moves the nonlinear stages further along the same Red as the knob rises:
// 5 sounds like the old 10, 10 like 14, 15 like 17.6, 20 like 21.3. From 25 up nothing changes. The tone
// shelves keep following the displayed setting. Off = 3.0.1 exactly.
#ifndef LUSTRE_EARLY_RED
 #define LUSTRE_EARLY_RED 1
#endif
inline double redTravel (double amount) noexcept
{
   #if LUSTRE_EARLY_RED
    const double k = 30.0 * juce::jlimit (0.0, 1.0, amount);
    if (k < 25.0) return (k + 6.6 * (1.0 - k / 25.0) * (1.0 - std::exp (-k / 1.2))) / 30.0;
   #endif
    return amount;
}

inline Voicing cashmereVoicing (bool redOn, bool blueOn, double r, double b, double drive, bool zener, bool smoothRed = kSmoothRed)
{
    using namespace detail;
    using namespace tables;
    const double h = drive;
    Voicing off = cashmereRed[0][0];
    off.even *= kTransformerEvenScale;
    off.core *= kTransformerCoreScale;
    auto lookup = [&] (double red, double blue)
    {
        if (redOn && blueOn) return off;   // the colours carry their own settings (below)
        if (redOn) return interp2 (cashmereRed, red, h);
        if (blueOn) return interp2 (cashmereBlue, blue, h);
        return off;
    };
    Voicing v = lookup (r, b);
    if (redOn && blueOn)
    {
        // Only the tone shelves are shared (below). The two nonlinear stages keep
        // their own drive, detector, flux, hysteresis and memory.
        const auto red = cashmereVoicing (true, false, r, 0.0, drive, false, smoothRed);
        const auto blue = cashmereVoicing (false, true, 0.0, b, drive, false);
        for (int j = 0; j < Voicing::kNum; ++j)
        {
            v.colours[0][(size_t) j] = red[j];
            v.colours[1][(size_t) j] = blue[j];
        }
    }
    else if (redOn || blueOn)
    {
        // Give the nonlinear stages a longer middle range, meeting the original endpoints at 0 and 30.
        const double red = redOn ? redTravel (r) : 0.0;
        const double blue = blueOn ? b : 0.0;
        const double overlap = red * blue;
        const double bend = 0.30 + 0.65 * overlap;
        auto amount = [bend] (double x) { return x - bend * x * x * (1.0 - x); };
        v = lookup (amount (red), amount (blue));

        // The emphasis is inverted after the knee. Keep bass energy out of the
        // broadband drive detector and let the flux stages supply the low harmonics.
        const double colour = red + blue - overlap;
        v.emphL -= 4.5 * colour;
        v.emphH += 0.5 * red - 7.5 * blue * (1.0 - 0.55 * red);
        v.drive *= 1.0 - 0.12 * blue - 0.08 * overlap;

        // Limit the sharp rise of the combined core near the middle of its grid.
        v.core *= 1.0 - 0.40 * overlap * (1.0 - overlap);
        // Avoid an early plateau of the even-order bass contribution with
        // both colours driven hard. This term vanishes for either colour alone.
        v.evenSat *= 1.0 + 0.35 * overlap * overlap;
        v.hyst *= 1.0 - 0.20 * colour;

        // Each colour works on its own zone (Red above ~1 kHz,
        // mainly 2-6 kHz, 2nd and 3rd harmonics, air and presence; Blue below ~400-500 Hz, mainly
        // 60-500 Hz, odd and even harmonics, warmth and weight; Both (purple) = both). Shelves at 2.5 kHz
        // and 200 Hz set how much of each band goes into the knee (inverted after it, so the tone doesn't
        // change); the transformer core (odd) and even-order flux (even) put distortion in the bass.
        // Both is built from these two (above). Measured: LustreMeasure bands.
        const double wr = std::min (1.0, kShiftReach * red);    // full from 15 on
        const double wb = std::min (1.0, kShiftReach * blue);
        // Red: the highs in, out of the bass
        v.emphH += kRedAirDb * wr;
        if (redOn)
        {
            // Keep the DRIVE response. A small midrange correction
            // tracks Blue's extra push with DRIVE, tapering out at Cashmere 30.
            const double trimDb = redSensitivityDb (red) - kRedDriveTrimDb * red
                                + 2.0 * drive * red * (1.0 - red);
            v.drive *= std::pow (10.0, trimDb / 20.0);
            // Ease out of the neutral knee by Red 10. A softer knee brings
            // quiet upper mids into saturation before the last few steps.
            const double knee = std::max (1.5, 1.3 + red);
            v.knee += std::min (1.0, red * 3.0) * (knee - v.knee);
            if (smoothRed)
            {
                // Move toward an analytic, round knee at working levels.
                // Retain the low-setting onset and taper the extra bias at full drive.
                const double mix = juce::jlimit (0.0, 1.0, (red - 0.35) / 0.30);
                v.knee += mix * (2.0 - v.knee);
                v.emphH -= 2.5 * wr;
                v.bias *= 1.0 + 0.75 * wr * (1.0 - 0.5 * drive);
                v.drive *= std::pow (10.0, (3.0 * wr + 9.0 * red * (1.0 - red)) / 20.0);
            }
        }
        v.emphL -= kRedLowCutDb * wr;
        // The flux stages (core, even term, hysteresis) are what put Red's distortion in the lows on music:
        // the even term rectifies the sub-bass (its corner is 9-18 Hz), the core carries 80 Hz-2.5 kHz
        // (LustreMeasure music). Single
        // tones barely showed it, so the first cut (60 %) was too light.
        if (redOn)   // (this block also runs for Blue alone, where red = 0)
        {
            v.core *= kTransformerCoreScale;   // Red 0 = the transformer alone, lightened like Cashmere off
            v.even *= kTransformerEvenScale;
        }
        v.core *= 1.0 - kRedCoreCut * wr;
        v.even *= 1.0 - kRedEvenCut * wr;
        v.hyst *= 1.0 - kRedCoreCut * wr;
        // Blue: the lows and low-mids in, more core (odd) and even flux, out of the top
        v.emphL += kBlueWarmDb * wb;
        v.drive *= std::pow (10.0, -kBlueDriveTrimDb * blue / 20.0);
        v.core += kBlueCoreAdd * wb;               // a fixed amount, so the middle settings get odd harmonics too
        v.even *= 1.0 + kBlueEvenAdd * wb;
        v.evenFc *= 1.0 + kBlueEvenFcAdd * wb;   // spread the even flux term up into the low-mids
        v.hyst += kBlueHyst * wb;                 // core hysteresis: low-frequency odd harmonics without squashing the bass
        v.emphH -= kBlueTopCutDb * wb;
    }
    for (int j = 0; j < Voicing::kNum; ++j) v.transformer[(size_t) j] = off[j];
    // The shaped network relaxes correction as each Cashmere control rises.
    #if LUSTRE_FEEDBACK_MODE >= 2
    #if LUSTRE_FEEDBACK_MODE == 4
    // Blue's flux weighting reaches full strength by 15. Spread the added
    // sound over the remaining travel while keeping both endpoints intact.
    if (blueOn)
        v.blueMix = std::pow (10.0, -0.5 * (1.0 - b * b) * (1.0 - std::exp (-15.0 * b)));
    v.programReturns = {redOn ? nominalReturn (redTravel (r)) : 0.0, blueOn ? nominalReturn (b) : 0.0};
    #elif LUSTRE_FEEDBACK_MODE == 3
    v.transformerReturn = 0.30;
    #endif
    v.shaped = true;
    v.feedback = { redOn ? 0.28 - 0.20*redTravel (r) : 0.0, blueOn ? 0.32 - 0.22*b : 0.0 };
    #elif LUSTRE_FEEDBACK_MODE == 1
    auto gain = [] (double x) { return 0.4 - 0.32 * x; };
    v.feedback = { redOn ? gain (r) : 0.0, blueOn ? gain (b) : 0.0 };
    #endif
    v.airSeconds = redOn ? kAirSeconds * std::pow (redTravel (r), kAirPower) : 0.0;   // Depth (RedDepth.h)
    v.zones = (redOn ? 1u : 0u) | (blueOn ? 2u : 0u);
    v.zener = zener ? 1.0 : 0.0;
    // DRIVE sets the Zener's intensity, kept subtle: the ceiling moves kZenerDriveDb over the knob,
    // DRIVE 25 = kZenerCeil (the fixed Zener of 2026-12-09), 0 = 10 dB higher (nearly clean),
    // 30 = 2 dB lower. Set whether the Zener is on or not, so switching it only glides the amount.
    v.zenerThr = kZenerCeil * std::pow (10.0, kZenerDriveDb * (kZenerDriveRef - juce::jlimit (0.0, 1.0, drive)) / 20.0);
    v.tiltH = redOn ? kRedToneDb * r : 0.0;
    v.tiltL = blueOn ? kBlueToneDb * b : 0.0;
    v.tiltHf = kRedToneHz;
    v.tiltLf = kBlueToneHz;
    if (redOn && blueOn)   // both colours work on the same, shared tone
        for (auto& c : v.colours)
            for (int j = 0; j < 4; ++j) c[(size_t) j] = v[j];
    normalise (v);
    return v;
}

} // namespace lustre
