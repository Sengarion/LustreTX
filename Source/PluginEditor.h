#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <map>
#include "PluginProcessor.h"
#include "HarmonicsDrawer.h"
#include "SaturationOnset.h"

// ---------------------------------------------------------------------------
// The rendered UI images (Blender, Tools/ui/render_assets.py), shared by every open editor in the process.
// Kept light: nothing is decoded up front; each image is decoded once when first drawn, scaled down to the
// exact physical pixel size it is shown at (area-averaged, so it stays crisp) and only that copy is kept.
// Painting is then a 1:1 blit. With no images built in, has() is false and the editor draws procedurally.
class UiImages
{
public:
    UiImages();
    bool has (const juce::String& name) const { return sources.count (name) > 0; }
    // Draws image 'name' (file name without extension) stretched over 'dest'. False if there is no such image.
    bool draw (juce::Graphics&, const juce::String& name, juce::Rectangle<float> dest, float opacity = 1.0f);
    size_t cachedBytes() const;
    // Something to paint into each scaled copy of 'name' once, when it is made (e.g. the vignette on the panel).
    void setFinisher (const juce::String& name, std::function<void (juce::Image&)> fn) { finishers[name] = std::move (fn); }
    // While an editor is being resized, an image not cached at the new size is drawn from another
    // size of it (stretched) instead of being decoded and rescaled on every step of the drag.
    int liveResizes = 0;
    // Editors open in the process. The decoded copies outlive the editors (each LustreAudioProcessor
    // holds the cache, so reopening a window doesn't decode every PNG again: 35-40 ms -> a few ms);
    // when the last editor closes, only the sizes it was drawing at are kept (about 5-8 MB at 2x).
    int openEditors = 0;
    void keepOnlyLatestScale();
private:
    std::map<juce::String, std::function<void (juce::Image&)>> finishers;
    struct Source { const char* data; int size; };
    std::map<juce::String, Source> sources;
    struct Scaled { juce::Image img; juce::uint64 lastUse = 0; float scale = 1.0f; };   // scale: physical px per panel unit
    std::map<juce::String, Scaled> scaled;   // "<name>@<w>x<h>" (physical pixels)
    juce::uint64 useTick = 0;
    void evict();   // least recently used sizes go once the cache passes its budget (scaling makes new sizes)
};

class AnalogLookAndFeel : public juce::LookAndFeel_V4
{
public:
    AnalogLookAndFeel();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider&) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
    juce::Font getPopupFont() { return juce::FontOptions (13.0f, juce::Font::bold); }

    juce::SharedResourcePointer<UiImages> images;

    // Draws a rendered panel LED (off image, then the on image faded in by 'level' 0..1) centred at c,
    // with the lens 'lensDiameter' across. Returns false if there are no images for that colour.
    bool drawLed (juce::Graphics&, juce::Colour colour, juce::Point<float> c, float lensDiameter, float level) const;
};

// 16-segment stereo LED meter (dBu)
class LedMeter : public juce::Component
{
public:
    void setLevels (float l, float r);
    void paint (juce::Graphics&) override;
private:
    float lvl[2] { -100.0f, -100.0f }, hold[2] { -100.0f, -100.0f };
    int holdTicks[2] { 0, 0 };
};

// Input level LED bar (peak after the input trim, dBFS, -30..+6; 1.5 dB steps from -18 up). Its colours
// follow the current settings: green below where the saturation begins (0.1 % THD), amber up to where
// it is clearly driven (1 %), red above; small marks above the bar show both points exactly.
class InputMeter : public juce::Component, public juce::SettableTooltipClient
{
public:
    InputMeter();
    void setPeak (float db);                    // this frame's peak (30 Hz): fast attack, peak hold, release
    void setOnset (float begins, float driven);
    void paint (juce::Graphics&) override;
    static constexpr int kSegs = 20;
    static float segLow (int i) noexcept { return i < 4 ? -30.0f + 3.0f * (float) i : -18.0f + 1.5f * (float) (i - 4); }
private:
    juce::Rectangle<float> bar() const;
    float xFor (float db) const;
    float lvl = -100.0f, hold = -100.0f, begins = 99.0f, driven = 99.0f;
    int holdTicks = 0;
};

// A word "written" on the panel by hand (a pen-stroke path, not a font): faint when off, solid
// when on. Used for Mono.
// Input calibration, engraved under the Input knob ("0 VU = -20 dBFS"): click for a menu, wheel steps
// 1 dB, double-click returns to neutral.
class CalibrationLabel : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit CalibrationLabel (juce::RangedAudioParameter&);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    float getValue() const noexcept { return value; }
private:
    void showMenu();
    void set (float v);
    juce::RangedAudioParameter& param;
    juce::ParameterAttachment attachment;
    float value = -20.0f;
    float wheelAcc = 0.0f;
};

class ScribbleToggle : public juce::ToggleButton
{
public:
    explicit ScribbleToggle (const juce::String& name);
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
private:
    juce::Path stroke;   // the handwriting, in its own units (about 86 x 40)
};

// ---------------------------------------------------------------------------
class LustreAudioProcessorEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit LustreAudioProcessorEditor (LustreAudioProcessor&);
    ~LustreAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void updateEnablement();
    void repaintPanel (juce::Rectangle<int> logical);   // repaint() for an area in panel (unscaled) units
    float uiScale = 1.0f;     // window size / the panel's 1100 x 420 design size
    int resizeSettle = 0;     // frames until a resize counts as finished (then images are rescaled exactly)
    void syncLinked (juce::Slider& from, juce::Slider& to);
    void stepCashmere();
    bool redOn() const, blueOn() const;
    void setupKnob (juce::Slider&, const char* paramId, juce::Colour accent, int ticks, bool big);
    // push button: 'led' = colour of its lit lens (transparent = a plain anodized cap, pushed in when on)
    void setupButton (juce::ToggleButton&, juce::Colour anodize, juce::Colour led, const juce::String& legend);

    LustreAudioProcessor& proc;
    AnalogLookAndFeel lnf;
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;

    juce::Slider inputKnob, redKnob, blueKnob, harmKnob, outputKnob, mixKnob, osKnob;
    juce::ToggleButton autoGainBtn, cashmereBtn, linkBtn, zenerBtn;
    juce::ToggleButton matchBtn, tolBtn, memBtn, depthBtn;
    ScribbleToggle monoBtn { "Mono" };   // cashmereBtn steps Off -> Red -> Blue -> Both
    std::vector<std::unique_ptr<SA>> sliderAtt;
    std::vector<std::unique_ptr<BA>> buttonAtt;
    bool syncing = false;
    int enableState = -1;

    LedMeter meter;
    InputMeter inMeter;
    CalibrationLabel calLabel { *proc.apvts.getParameter (ParamIDs::calibration) };
    lustre::SaturationOnset onset;   // background thread: where the current settings start to saturate
    juce::TooltipWindow tooltips { this, 700 };
    HarmonicsDrawer drawer { proc };   // on top of everything; slides up from the bottom edge
    float driveLed[2] { 0, 0 };

    juce::Image panelTexture;
    juce::Rectangle<int> secInput, secCashmere, secOutput;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LustreAudioProcessorEditor)
};
