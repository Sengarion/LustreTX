#pragma once
// Interleaved stereo 48 kHz float32 in/out. Compensate host latency.
// Compare private return strengths with identical settings and initial state.
inline int transformerMix (const char* src, const char* dst, double strength, bool hot, bool dynamic = false)
{
    juce::ScopedNoDenormals guard;
    if (!std::isfinite (strength) || std::ifstream (dst, std::ios::binary).good()) return 30;
    std::ifstream in (src, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() <= 0 || in.tellg() % 8 != 0 || strength < 0 || strength > 0.60) return 30;
    const auto frames = std::int64_t (in.tellg()) / 8;
    in.seekg (0);
    std::ofstream out (dst, std::ios::binary);
    constexpr int block = 1024;
    auto v = lustre::cashmereVoicing (true, true, (hot ? 26 : 20)/30., (hot ? 15 : 10)/30.,
                                   (hot ? 20 : 10)/30., hot);
    v.transformerReturn = strength;
    if (dynamic) v.programReturns = {lustre::nominalReturn ((hot ? 26 : 20)/30.),
                                     lustre::nominalReturn ((hot ? 15 : 10)/30.)};
    lustre::CashmereEngine engine;
    engine.broaderRed = dynamic;
    engine.protectSub = dynamic;
    engine.adaa = engine.limit20k = true;
    engine.setChannelTolerance (true);
    engine.setBiasMemory (true);
    engine.setVoicing (v);
    engine.prepare (48000, block, 2);
    engine.setOversamplingIndex (2, true);
    engine.reset();
    const int delay = int (engine.getLatency());
    if (!v.shaped || delay != (dynamic ? 3749 : 389)) return 31;
    juce::AudioBuffer<float> buffer (2, block);
    juce::dsp::AudioBlock<float> audio (buffer);
    for (std::int64_t j = 0; j < frames + delay; j += block)
    {
        float data[block*2] {};
        if (j < frames && !in.read (reinterpret_cast<char*> (data), std::min<std::int64_t> (block,frames-j)*8)) return 32;
        for (int i=0;i<block;++i)
            for (int c=0;c<2;++c) buffer.setSample (c,i,data[2*i+c]);
        engine.process (audio);
        if (dynamic) std::printf ("%lld,%.8f,%.8f\n", (long long) j, engine.programGain (0), engine.programGain (1));
        for (int i=0;i<block;++i)
            for (int c=0;c<2;++c)
            {
                const float x = buffer.getSample (c,i);
                if (!std::isfinite (x)) return 33;
                data[2*i+c] = x;
            }
        const int skip = int (std::clamp<std::int64_t> (delay-j, 0, block));
        out.write (reinterpret_cast<char*> (data+2*skip), 8*(std::min<std::int64_t> (block,frames+delay-j)-skip));
        if (engine.feedbackFailures() || engine.getRecoveries()) return 34;
    }
    out.close();
    return out ? 0 : 35;
}
