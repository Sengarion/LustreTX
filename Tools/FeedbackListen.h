#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>
#include <cstdio>

// Original deterministic eight-bar listening excerpt. All voices are generated here.
inline int feedbackListen (const char* outputDirectory, bool driven = false)
{
    juce::ScopedNoDenormals guard;
    const auto dir = juce::File::getCurrentWorkingDirectory().getChildFile (outputDirectory);
    if (dir.createDirectory().failed()) return 20;
    constexpr int rate = 48000, beat = 28800, length = 32 * beat + rate, block = 256;
    constexpr double tau = 6.283185307179586;
    juce::AudioBuffer<float> music (2, length);
    music.clear();
    juce::Random rng (7933);
    auto hz = [] (int midi) { return 440.0 * std::exp2 ((midi - 69) / 12.0); };
    auto add = [&] (int pos, double sample, double pan)
    {
        music.addSample (0, pos, float (sample * (1 - pan)));
        music.addSample (1, pos, float (sample * (1 + pan)));
    };
    auto voice = [&] (int start, int midi, double duration, double volume, double pan, bool bass)
    {
        const double step = tau * hz (midi) / rate;
        const int count = std::min (length - start, int (duration * rate));
        for (int i = 0; i < count; ++i)
        {
            const double t = double (i) / rate, p = i * step;
            const double env = (1 - std::exp (-550*t)) * std::min (1.0, (count-i)/1800.0);
            const double sound = bass
                ? std::exp (-1.4*t) * (std::sin (p) + 0.36*std::sin (2*p)
                    + 0.21*std::sin (3*p) + 0.17*std::exp (-12*t)*std::sin (6*p))
                : std::exp (-2.1*t) * (std::sin (p + 0.9*std::exp (-8*t)*std::sin (2.003*p))
                    + 0.31*std::sin (1.003*p) + 0.25*std::exp (-5*t)*std::sin (4.015*p));
            add (start+i, volume * env * sound, pan);
        }
    };
    constexpr int roots[] = { 29, 28, 26, 33, 29, 28, 26, 31 };
    constexpr int chords[][4] = {
        { 57,60,64,67 }, { 55,59,62,67 }, { 53,57,60,64 }, { 55,60,64,71 },
        { 57,60,64,67 }, { 55,59,62,67 }, { 53,57,60,64 }, { 55,59,62,69 }
    };
    constexpr int hook[][3] = {
        {76,79,81}, {79,76,74}, {72,76,74}, {71,72,76},
        {81,84,83}, {79,76,74}, {72,76,77}, {74,71,72}
    };
    for (int bar = 0; bar < 8; ++bar)
    {
        const int base = bar * beat * 4;
        for (int j = 0; j < 4; ++j)
        {
            const double pan = j % 2 ? 0.37 : -0.41;
            voice (base+j*153, chords[bar][j], 1.4, 0.079, pan, false);
            voice (base+beat*5/2+j*96, chords[bar][j], 0.73, 0.053, -pan, false);
        }
        for (int j = 0; j < 3; ++j)
            voice (base + beat*(j==0 ? 3 : j==1 ? 6 : 12)/4, hook[bar][j],
                   j==2 ? 0.89 : 0.44, 0.081, j==1 ? 0.21 : -0.14, false);
        for (int s : { 0, 6, 8, 11, 14 })
            voice (base+s*beat/4, roots[bar]+(s==6 ? 12 : s==11 ? 7 : 0),
                   s==0 ? 0.73 : s==8 ? 0.39 : 0.23, s==11 ? 0.14 : 0.23, 0, true);
        for (int s = 0; s < 16; ++s)
        {
            const int start = base + s*beat/4 + (s%2 ? 605 : 0);
            const bool kick = s==0 || s==6 || s==8 || (bar%2 && s==14);
            const bool snare = s==4 || s==12;
            const double hat = s%2 ? 0.026 : s%4 ? 0.088 : 0.055;
            double previous = 0, low = 0;
            for (int i = 0; i < (kick ? 20160 : snare ? 14400 : 9600); ++i)
            {
                const double t = double (i)/rate;
                const double noise = rng.nextDouble()*2-1;
                low += 0.37*(noise-low);
                const double env = std::min (1.0, i/15.0);
                add (start+i, hat*env*(noise-previous)*std::exp (-(s==14 ? 21 : 85)*t),
                     s%2 ? -0.29 : 0.39);
                previous = noise;
                if (kick)
                    add (start+i, 0.58*env*std::exp (-13*t)*
                         std::sin (tau*(51*t+2.42*(1-std::exp (-56*t)))) + 0.14*noise*std::exp (-470*t), 0);
                if (snare)
                    add (start+i, env*(0.26*std::exp (-26*t)*std::sin (tau*186*t)
                         + 0.49*std::exp (-20*t)*(0.66*low+0.34*noise)), -0.07);
            }
        }
    }
    // Stereo early reflections, then mild bus compression before the identical feeds.
    for (int i = 0; i < length; ++i)
        for (int c = 0; c < 2; ++c)
        {
            const int delay = c ? 5849 : 4073;
            double x = music.getSample (c,i);
            if (i >= delay) x += 0.107 * music.getSample (1-c,i-delay);
            const double fade = std::min (1.0, (length-i)/12000.0);
            music.setSample (c,i,float (fade * std::tanh (1.64*x)));
        }
    music.applyGain (0.91f / music.getMagnitude (0, length));
    juce::AudioBuffer<float> renders[2];
    double rms[2] {}, peak[2] {};
    for (int variant = 0; variant < 2; ++variant)
    {
        auto v = lustre::cashmereVoicing (true, true, driven ? 1.0 : 20.0/30, driven ? 1.0 : 15.0/30, driven ? 1.0 : 10.0/30, driven);
        if (!variant) { v.feedback = {}; v.shaped = false; }
        else if (!v.shaped) return 21;
        lustre::CashmereEngine engine;
        engine.limit20k = engine.adaa = true;
        engine.setBiasMemory (true);
        engine.setVoicing (v);
        engine.prepare (rate, block, 2);
        engine.setOversamplingIndex (2, true);
        engine.reset();
        const int delay = int (engine.getLatency());
        if (delay != 389) return 22;
        auto& render = renders[variant];
        render.setSize (2, length+delay);
        render.clear();
        for (int c = 0; c < 2; ++c) render.copyFrom (c,0,music,c,0,length);
        juce::dsp::AudioBlock<float> all (render);
        for (int i = 0; i < length+delay; i += block)
        {
            auto part = all.getSubBlock (size_t (i), size_t (std::min (block,length+delay-i)));
            engine.process (part);
        }
        if (engine.feedbackFailures()) return 23;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < length; ++i)
            {
                const double x = render.getSample (c,i+delay);
                if (!std::isfinite (x)) return 24;
                render.setSample (c,i,float (x));
                peak[variant] = std::max (peak[variant], std::abs (x));
                rms[variant] += x*x;
            }
        rms[variant] = std::sqrt (rms[variant]/(2*length));
        if (!(rms[variant] > 0.001)) return 25;
    }
    const double target = 0.88 / std::max (peak[0]/rms[0],peak[1]/rms[1]);
    for (int v = 0; v < 2; ++v)
    {
        auto& render = renders[v];
        render.applyGain (0, length, float (target/rms[v]));
        const double actualPeak = render.getMagnitude (0,length);
        const double l = render.getRMSLevel (0,0,length), r = render.getRMSLevel (1,0,length);
        const double actualRms = std::sqrt ((l*l+r*r)/2);
        if (!(actualPeak < 0.89 && std::abs (20*std::log10 (actualRms/target)) < 0.01)) return 26;
        const auto file = dir.getChildFile (v ? "Lustre-v3-shaped.wav" : "Lustre-v233.wav");
        juce::TemporaryFile tmp (file);
        {
            std::unique_ptr<juce::OutputStream> stream = tmp.getFile().createOutputStream();
            if (!stream) return 27;
            auto options = juce::AudioFormatWriterOptions().withSampleRate (rate)
                .withNumChannels (2).withBitsPerSample (24);
            auto writer = juce::WavAudioFormat().createWriterFor (stream, options);
            if (!writer || !writer->writeFromAudioSampleBuffer (render,0,length)) return 28;
        }
        if (!tmp.overwriteTargetFileWithTemporary()) return 29;
        std::printf ("%s  %.4f dBFS RMS  %.3f dBFS sample peak  %.4f dB trim  389 samples compensated\n",
                     file.getFileName().toRawUTF8(), 20*std::log10 (actualRms),
                     20*std::log10 (actualPeak), 20*std::log10 (target/rms[v]));
    }
    return 0;
}
