#pragma once
// Included after CashmereStage. Legacy Red filters its generated bass. The common
// delayed tone path carries the complete spectrum, including the transition.
namespace lustre
{
// Original knee. The alternate smooth curve remains available offline.
inline constexpr bool kSmoothRed = false;
#if LUSTRE_FEEDBACK_MODE == 4
inline constexpr bool kBroaderRed = true;
#else
inline constexpr bool kBroaderRed = false;
#endif
struct ColourInput
{
    std::vector<float> taps;
    static int radius (double rate) { return juce::jmax (1, juce::roundToInt (rate * (224.0 / 48000.0))); }

    // The curve chosen by ear. Cubic Hermite interpolation of dB versus
    // log frequency, with monotone slopes.
    static double broaderGain (double f) noexcept
    {
        if (f <= 25.0) return 0.0;
        if (f < 50.0)
        {
            const double a = std::sin (kPi * (f - 25.0) / 50.0);
            return 0.06309573444801933 * a * a;
        }
        if (f >= 16000.0) return 0.251188643150958;
        struct Knot { double hz, db, slope; };
        static constexpr Knot curve[] {
            {50,-24,8.65617025}, {100,-18,8.65617025}, {200,-12,6.92493620},
            {400,-8,6.55493897}, {600,-5,6.57712707}, {1000,-2,3.93739812},
            {2000,0,0}, {6000,0,0}, {10000,-6,-12.24161374}, {16000,-12,0}
        };
        size_t j = 1;
        while (curve[j].hz < f) ++j;
        const auto& a = curve[j-1];
        const auto& b = curve[j];
        const double width = std::log (b.hz / a.hz);
        const double u = std::log (f / a.hz) / width;
        const double db = a.db + (b.db-a.db)*u*u*(3-2*u)
                        + width*u*(1-u)*((1-u)*a.slope-u*b.slope);
        return std::pow (10.0, db / 20.0);
    }

    // Prepare once, retaining the existing symmetric FIR and host latency.
    // Distribute the truncation error at DC over the entire kernel.
    void designBroader (double rate, int m)
    {
        const int n = juce::nextPowerOfTwo (32*m);
        juce::dsp::FFT fft (std::ilogb (double (n)));
        std::vector<float> data (size_t (2*n), 0.0f);
        for (int i = 0; i <= n/2; ++i)
            data[size_t (2*i)] = float (broaderGain (rate*i/n));
        fft.performRealOnlyInverseTransform (data.data());
        double dc = data[0];
        for (int i = 1; i <= m; ++i) dc += 2.0 * data[size_t (i)];
        const double correction = dc / (2*m+1);
        for (int i = 0; i <= m; ++i)
            taps[size_t (m-i)] = taps[size_t (m+i)] = float (data[size_t (i)] - correction);
    }

    void design (double rate, bool red, bool smoothRed = kSmoothRed, bool broader = kBroaderRed)
    {
        const int m = radius (rate);
        taps.resize ((size_t) (2 * m + 1));
        if (red && broader && !smoothRed) { designBroader (rate, m); return; }
        // Kaiser-windowed sinc. Weighted corners give a soft shoulder and a
        // steep stop band. Only taper the signal feeding Red, never the dry path.
        auto i0 = [] (double x)
        {
            double sum = 1, term = 1;
            for (int k = 1; k <= 18; ++k) { term *= x * x / (4.0 * k * k); sum += term; }
            return sum;
        };
        const double norm = i0 (7.5);
        for (int i = 0; i <= m; ++i)
        {
            const double t = 2 * kPi * i / rate;
            auto lp = [&] (double f)
            {
                f = std::min (rate * 0.5, f);
                return i ? std::sin (t * f) / (kPi * i) : 2 * f / rate;
            };
            double h;
            if (red)
            {
                const double lo = std::min (smoothRed ? 2300.0 : 6000.0, rate * 0.5);
                const double hi = std::min (smoothRed ? 5900.0 : 12000.0, rate * 0.5);
                const double air = smoothRed ? 0.10 : 0.25;
                const double roll = hi == lo ? lp (lo) : i == 0 ? (lo + hi) / rate
                    : (std::cos (t * lo) - std::cos (t * hi)) / ((hi - lo) * t * kPi * i);
                h = (i == 0 ? air : 0.0) + (1.0 - air) * roll - 0.56 * lp (892) - 0.44 * lp (1350);
            }
            else h = 0.47 * lp (470) + 0.53 * lp (717);
            const double x = (double) i / m;
            taps[(size_t) (m-i)] = taps[(size_t) (m+i)] = (float) (h * i0 (7.5 * std::sqrt (1 - x*x)) / norm);
        }
        // Exact DC target, also after quantising the coefficients.
        double dc = 0;
        for (float v : taps) dc += v;
        taps[(size_t) m] += (float) ((red ? 0.0 : 1.0) - dc);
    }

    void filter (const float* history, float* dst, int n) const noexcept
    {
       #if JUCE_MAC || JUCE_IOS
        // Symmetry makes forward correlation identical to convolution.
        vDSP_conv (history, 1, taps.data(), 1, dst, 1, (vDSP_Length) n, (vDSP_Length) taps.size());
       #else
        for (int i = 0; i < n; ++i)
        {
            double sum = 0;
            for (size_t j = 0; j < taps.size(); ++j) sum += history[(size_t) i + j] * taps[j];
            dst[i] = (float) sum;
        }
       #endif
    }
};

class CashmerePath
{
    using Block = juce::dsp::AudioBlock<float>;
    CashmereStage output;
    struct Colour
    {
        ColourInput input;
        CashmereStage stage;
        bool running = false;
    };
    std::array<Colour, 2> colours;
    juce::AudioBuffer<float> history, filtered;
    CashmereStage linear;
    RedDepth depth;
    juce::AudioBuffer<float> reference;
    int m = 0, extra = 0;
    std::array<std::atomic<float>, 2> led {};
public:
    static constexpr int kMaxChannels = CashmereStage::kMaxChannels;
    bool broaderRed = kBroaderRed;
    bool smoothRed = kSmoothRed, protectSub = false, analysis = false, limit20k = true, adaa = false;

    void prepare (double rate, int maxBlock, int channels, int index)
    {
        m = ColourInput::radius (rate);
        extra = RedResidualFilter::delay (rate);
        history.setSize (channels, maxBlock + 2*m + extra + 8);
        filtered.setSize (channels, maxBlock);
        output.limit20k = limit20k;
        output.prepare (rate, maxBlock, channels, index);
        if (protectSub)
        {
            reference.setSize (channels, maxBlock);
            linear.stageEnabled = false;
            linear.limit20k = limit20k;
            linear.prepare (rate, maxBlock, channels, index);
        }
        for (size_t i = 0; i < colours.size(); ++i)
        {
            auto& c = colours[i];
            c.input.design (rate, i == 0, smoothRed, broaderRed);
            c.stage.residualOnly = true;
            c.stage.filterRed = i == 0;
            c.stage.wideRedOutput = (protectSub || broaderRed) && i == 0;
            // The Red knee is steeper. Limit its drive spread to ±1.2%
            // so hard-driven upper mids remain centred.
            c.stage.driveSpread = i == 0 ? 0.6 : 1.0;
            c.stage.prepare (rate, maxBlock, channels, index);
        }
        depth.prepare (rate, maxBlock);
        reset();
    }

    void setVoicing (const Voicing& v) noexcept
    {
        output.stageEnabled = v.zones == 0;
        depth.setTarget (v.depth);
        // Keep the full-band transformer on its Cashmere Off coefficients while
        // fading. A colour's knee must never see the unfiltered input.
        auto master = v;
        if (v.zones != 0)
        {
            for (int j = 0; j < Voicing::kNum; ++j) master[j] = v.transformer[(size_t) j];
            master.tiltH = v.tiltH; master.tiltHf = v.tiltHf;
            master.tiltL = v.tiltL; master.tiltLf = v.tiltLf;
            master.zener = v.zener; master.zenerThr = v.zenerThr;
            master.gainDb = v.gainDb;
        }
        master.transformerReturn = 0.0;
        output.setVoicing (master);
        master.zener = 0.0;
        linear.setVoicing (master);
        for (size_t i = 0; i < colours.size(); ++i)
        {
            auto& s = colours[i].stage;
            s.stageEnabled = (v.zones & (1u << i)) != 0;
            if (s.stageEnabled)
            {
                s.shapedFeedback = v.shaped;
                s.targetLoopGain = juce::jlimit (0.0, v.shaped ? 0.35 : 0.5, v.feedback[i]);
                auto colour = v.colour (i);
                colour.transformerReturn = v.shaped ? juce::jlimit (0.0, 0.60, v.transformerReturn) : 0.0;
                s.setVoicing (colour);
            }
        }
    }

    double programGain (size_t i) const noexcept { return colours[i].stage.detector.gain(); }
    size_t feedbackFailures() const noexcept
    {
        return colours[0].stage.solverFailures + colours[1].stage.solverFailures;
    }

    void reset()
    {
        history.clear();
        depth.reset();
        output.reset(); if (protectSub) linear.reset();
        for (auto& c : colours) { c.stage.reset(); c.running = c.stage.stageEnabled; }
    }
    void release() { output.release(); linear.release(); for (auto& c : colours) c.stage.release(); }
    void setOutputDelay (double d) { output.setOutputDelay (d); if (protectSub) linear.setOutputDelay (d); }
    double getLatencySamples() const { return m + extra + output.getLatencySamples(); }
    void snapToTarget() noexcept
    {
        output.snapToTarget(); if (protectSub) linear.snapToTarget();
        depth.snap();
        for (auto& c : colours) { c.stage.snapToTarget(); c.running = c.stage.stageEnabled; }
    }
    void setApplyVoicingGain (bool b) noexcept { output.setApplyVoicingGain (b); linear.setApplyVoicingGain (b); }
    void setBiasMemory (bool b) noexcept { output.setBiasMemory (b); for (auto& c : colours) c.stage.setBiasMemory (b); }
    void setChannelTolerance (bool b) noexcept { output.setChannelTolerance (b); for (auto& c : colours) c.stage.setChannelTolerance (b); }
    void adoptStateFrom (const CashmerePath& other) noexcept
    {
        depth.adopt (other.depth);
        output.adoptStateFrom (other.output); if (protectSub) linear.adoptStateFrom (other.linear);
        for (size_t i = 0; i < colours.size(); ++i)
        {
            colours[i].stage.adoptStateFrom (other.colours[i].stage);
            colours[i].running = other.colours[i].running;
        }
    }
    float getDriveLed (int c) const noexcept { return led[(size_t) juce::jlimit (0, 1, c)].load(); }
    const float* getResidual (int c) const noexcept { return output.getResidual (c); }
    const float* getClean (int c) const noexcept { return protectSub ? reference.getReadPointer (c) : output.getClean (c); }

    void process (Block& block)
    {
        const int n = (int) block.getNumSamples(), nc = (int) block.getNumChannels();
        // Depth reads the newest input, ahead of Red's filtered band. It keeps listening while Red is on,
        // so switching it on starts from the current level; its gain is only used when it is active.
        const double* lift = nullptr;
        if (depth.active() || colours[0].stage.stageEnabled)
        {
            const float* newest[2] { block.getChannelPointer (0), block.getChannelPointer (nc > 1 ? 1 : 0) };
            const bool used = depth.active();
            const double* g = depth.process (newest, nc, n);
            if (used) lift = g;
        }
        for (int j = 0; j < nc; ++j)
        {
            auto* h = history.getWritePointer (j);
            auto* x = block.getChannelPointer ((size_t) j);
            std::copy_n (x, n, h + 2*m + extra);
            // Clean and Blue read the older window. Red reads the latest
            // window and acquires the same delay in its residual filter.
            std::copy_n (h + m, n, x);
        }
        // Every input sees the same upsampling filters. Sum only the nonlinear
        // corrections at the oversampled rate, then run Zener and decimate once.
        Block sum;
        float peak[2] {};
        for (auto& c : colours)
        {
            auto& s = c.stage;
            if (! c.running && ! s.stageEnabled) continue;
            if (! c.running)
            {
                s.reset();
                s.stageMix.setCurrentAndTargetValue (0);
                c.running = true;
            }
            s.adaa = adaa;
            for (int j = 0; j < nc; ++j)
                c.input.filter (history.getReadPointer (j) + (s.filterRed ? extra : 0), filtered.getWritePointer (j), n);
            Block band (filtered.getArrayOfWritePointers(), (size_t) nc, (size_t) n);
            auto added = s.filterRed ? s.processUp (band, nullptr, lift, depth.airAmounts()) : s.processUp (band);
            if (sum.getNumSamples() == 0) sum = added;
            else sum.add (added);
            for (int j = 0; j < nc; ++j) peak[j] = std::max (peak[j], s.getDriveLed (j));
            if (! s.stageEnabled && ! s.stageMix.isSmoothing()) c.running = false;
        }
        for (int j = 0; j < nc; ++j)
        {
            auto* h = history.getWritePointer (j);
            std::memmove (h, h + n, (size_t) (2*m + extra) * sizeof (float));
        }
        output.adaa = adaa;
        output.limit20k = limit20k;
        output.analysis = analysis && !protectSub;
        if (protectSub)
        {
            // Match tone, oversampling, DC block and padding sample for sample.
            Block twin (reference.getArrayOfWritePointers(), (size_t) nc, (size_t) n);
            twin.copyFrom (block);
            linear.limit20k = limit20k;
            linear.processUp (twin);
            linear.finish (twin);
        }
        output.processUp (block, sum.getNumSamples() ? &sum : nullptr);
        output.finish (block);
        for (int j = 0; j < nc; ++j)
            led[(size_t) j].store (output.stageEnabled ? output.getDriveLed (j) : peak[j]);
    }
};
}
