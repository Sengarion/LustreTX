#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "PluginProcessor.h"

// ---------------------------------------------------------------------------
// The Harmonics drawer: a tab at the bottom edge of the panel; clicked, a drawer slides up over the
// lower part of the panel and shows, live, the spectrum of the clean signal (grey: an exact clean twin
// of the signal path) and of what Lustre's saturation adds to it (amber: the engine's output minus
// that twin). Both are taken after the input trim and the Cashmere / Zener, before Blend, the
// output trim and Match, so only what changes the drive moves the picture.
// While open it asks the processor for the analysis (LustreAudioProcessor::analysisOpen); closed,
// nothing is computed anywhere.
//
// Level: 0 dB = a full-scale sine. Each point is the power in a 1/12-octave band around it (divided
// by the Hann window's noise bandwidth, so a sine reads its own level); where the band is narrower
// than an FFT bin, the bin power is interpolated instead.
class SpectrumView : public juce::Component, private juce::Timer
{
public:
    explicit SpectrumView (LustreAudioProcessor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void setRunning (bool);
    // Fills the curves from whatever is in the processor's ring now (no smoothing); for snapshots.
    void updateNow();

    static constexpr int kPoints = 320;
    static constexpr float kMinDb = -100.0f, kMaxDb = 6.0f;

private:
    void timerCallback() override;
    void analyse (bool smooth);
    void prepareFft (double sampleRate);
    juce::Rectangle<float> plotArea() const;
    float xFor (double hz) const;
    float yFor (float db) const;

    LustreAudioProcessor& proc;
    double rate = 0.0;
    int order = 0, size = 0;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> win, bufOut, bufAdd, fftData, powOut, powAdd, cumOut, cumAdd;
    std::array<float, kPoints> dbOut {}, dbAdd {};
    juce::Image grid;   // background, legends and grid, drawn once per size
};

class HarmonicsDrawer : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit HarmonicsDrawer (LustreAudioProcessor&);

    // The drawer's geometry inside the editor: it is 'panelWidth' wide, centred, and slides up to
    // 'openHeight' above the editor's bottom edge. The tab stays visible when it's closed.
    static constexpr int kTabW = 66, kTabH = 18, kOpenHeight = 214;

    void setOpen (bool open, bool animate);
    bool isOpen() const noexcept { return target > 0.5f; }
    // Call from the editor's resized(): x, width and the editor's height.
    void place (int x, int width, int editorHeight);

    void paint (juce::Graphics&) override;
    bool hitTest (int x, int y) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint (tabArea()); }
    void mouseExit (const juce::MouseEvent&) override { repaint (tabArea()); }
    void mouseMove (const juce::MouseEvent&) override { repaint (tabArea()); }

    SpectrumView& getView() noexcept { return view; }

private:
    void timerCallback() override;
    void applyPosition();
    juce::Rectangle<int> tabArea() const { return { (getWidth() - kTabW) / 2, 0, kTabW, kTabH }; }
    juce::Rectangle<int> panelArea() const { return getLocalBounds().withTrimmedTop (kTabH); }

    LustreAudioProcessor& proc;
    SpectrumView view;
    float amount = 0.0f, target = 0.0f, from = 0.0f;   // 0 closed .. 1 open
    double animStart = 0.0;
    int baseX = 0, baseW = 0, editorH = 0;
};
