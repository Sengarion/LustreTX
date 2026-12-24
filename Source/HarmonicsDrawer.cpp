#include "HarmonicsDrawer.h"

using namespace juce;

namespace
{
    const Colour kPanelBg  { 0xff131416 };
    const Colour kLegend   { 0xfff3f2ee };
    const Colour kLegendDim{ 0xffb4b3ae };
    const Colour kAmber    { 0xffffa21f };
    const Colour kGreyLine { 0xffaeb2b9 };
    constexpr double kFLo = 20.0, kFHi = 20000.0;

    double pointHz (int i) { return kFLo * std::pow (kFHi / kFLo, (double) i / (SpectrumView::kPoints - 1)); }

    Font legendFont (float size, bool bold = true)
    {
        Font f (FontOptions (size, bold ? Font::bold : Font::plain));
        f.setExtraKerningFactor (0.12f);
        return f;
    }
}

// =============================================================================
SpectrumView::SpectrumView (LustreAudioProcessor& p) : proc (p)
{
    setOpaque (true);
    setInterceptsMouseClicks (false, false);
    dbOut.fill (kMinDb);
    dbAdd.fill (kMinDb);
}

void SpectrumView::prepareFft (double sampleRate)
{
    rate = sampleRate;
    // about 170 ms at any rate: 8192 points up to 48 kHz, 16384 up to 96 kHz, 32768 above
    order = 13;
    while (order < 15 && sampleRate / (double) (1 << order) > 6.0) ++order;
    size = 1 << order;
    fft = std::make_unique<dsp::FFT> (order);
    win.resize ((size_t) size);
    for (int i = 0; i < size; ++i)
        win[(size_t) i] = 0.5f - 0.5f * std::cos (MathConstants<float>::twoPi * (float) i / (float) size);   // periodic Hann
    bufOut.assign ((size_t) size, 0.0f);
    bufAdd.assign ((size_t) size, 0.0f);
    fftData.assign ((size_t) size * 2, 0.0f);
    for (auto* v : { &powOut, &powAdd }) v->assign ((size_t) size / 2 + 1, 0.0f);
    for (auto* v : { &cumOut, &cumAdd }) v->assign ((size_t) size / 2 + 2, 0.0f);
}

void SpectrumView::setRunning (bool on)
{
    if (on)
    {
        dbOut.fill (kMinDb);
        dbAdd.fill (kMinDb);
        startTimerHz (30);
    }
    else
        stopTimer();
    repaint();
}

void SpectrumView::updateNow() { analyse (false); repaint(); }

void SpectrumView::timerCallback()
{
    analyse (true);
    repaint (plotArea().toNearestInt().expanded (2));
}

void SpectrumView::analyse (bool smooth)
{
    const double sr = proc.getSampleRate();
    if (sr <= 0.0) return;
    if (sr != rate || fft == nullptr) prepareFft (sr);
    if (proc.copyScope (bufOut.data(), bufAdd.data(), size) != size) return;

    const double binHz = rate / (double) size;
    const float norm = 1.0f / ((float) size * 0.25f);   // a full-scale sine peaks at N/4 with a Hann window
    auto spectrum = [&] (const std::vector<float>& x, std::vector<float>& pw, std::vector<float>& cum)
    {
        for (int i = 0; i < size; ++i) fftData[(size_t) i] = x[(size_t) i] * win[(size_t) i];
        std::fill (fftData.begin() + size, fftData.end(), 0.0f);
        fft->performFrequencyOnlyForwardTransform (fftData.data(), true);
        for (int k = 0; k <= size / 2; ++k)
        {
            const float m = fftData[(size_t) k] * norm;
            pw[(size_t) k] = m * m;
            cum[(size_t) k + 1] = cum[(size_t) k] + pw[(size_t) k];
        }
    };
    spectrum (bufOut, powOut, cumOut);
    spectrum (bufAdd, powAdd, cumAdd);

    const int last = size / 2;
    // each bin is a unit-wide rectangle centred on it; C(x) = power from bin -0.5 to x
    auto integral = [last] (const std::vector<float>& pw, const std::vector<float>& cum, double x)
    {
        x = jlimit (-0.5, (double) last + 0.5, x);
        const int k = jlimit (0, last, (int) std::floor (x + 0.5));
        return (double) cum[(size_t) k] + (x + 0.5 - k) * (double) pw[(size_t) k];
    };
    auto interp = [last] (const std::vector<float>& pw, double c)
    {
        const int k = jlimit (0, last - 1, (int) std::floor (c));
        const double t = jlimit (0.0, 1.0, c - k);
        return (double) pw[(size_t) k] * (1.0 - t) + (double) pw[(size_t) k + 1] * t;
    };
    const double half = std::pow (2.0, 1.0 / 24.0);   // 1/12-octave bands
    auto band = [&] (const std::vector<float>& pw, const std::vector<float>& cum, double f)
    {
        const double c = f / binHz, lo = c / half, hi = c * half, w = hi - lo;
        if (w < 1.0) return interp (pw, c);
        return (integral (pw, cum, hi) - integral (pw, cum, lo)) / jmin (w, 1.5);   // 1.5 bins: Hann noise bandwidth
    };

    for (int i = 0; i < kPoints; ++i)
    {
        const double f = pointHz (i);
        const bool above = f > 0.5 * rate * 0.999;
        const float o = above ? kMinDb : jmax (kMinDb - 20.0f, (float) (10.0 * std::log10 (band (powOut, cumOut, f) + 1.0e-14)));
        const float a = above ? kMinDb : jmax (kMinDb - 20.0f, (float) (10.0 * std::log10 (band (powAdd, cumAdd, f) + 1.0e-14)));
        if (! smooth) { dbOut[(size_t) i] = o; dbAdd[(size_t) i] = a; continue; }
        // quick rise, ~0.2 s fall (at 30 frames a second)
        auto glide = [] (float& v, float n) { v += (n > v ? 0.6f : 0.15f) * (n - v); };
        glide (dbOut[(size_t) i], o);
        glide (dbAdd[(size_t) i], a);
    }
}

juce::Rectangle<float> SpectrumView::plotArea() const
{
    return getLocalBounds().toFloat().withTrimmedLeft (40.0f).withTrimmedRight (16.0f).withTrimmedTop (30.0f).withTrimmedBottom (22.0f);
}

float SpectrumView::xFor (double hz) const
{
    const auto r = plotArea();
    return r.getX() + r.getWidth() * (float) (std::log (hz / kFLo) / std::log (kFHi / kFLo));
}

float SpectrumView::yFor (float db) const
{
    const auto r = plotArea();
    return r.getY() + r.getHeight() * (0.0f - jlimit (kMinDb, kMaxDb, db)) / (0.0f - kMinDb);
}

void SpectrumView::resized() { grid = {}; }

void SpectrumView::paint (Graphics& g)
{
    const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    const int pw = roundToInt ((float) getWidth() * scale), ph = roundToInt ((float) getHeight() * scale);
    if (grid.isNull() || grid.getWidth() != pw || grid.getHeight() != ph)
    {
        grid = Image (Image::RGB, jmax (1, pw), jmax (1, ph), false);
        Graphics gg (grid);
        gg.addTransform (AffineTransform::scale (scale));
        gg.fillAll (kPanelBg);
        const auto r = plotArea();

        gg.setFont (legendFont (11.0f));
        gg.setColour (kLegend);
        gg.drawText ("HARMONICS", Rectangle<float> (r.getX(), 6.0f, 200.0f, 16.0f), Justification::centredLeft, false);
        // legend, top right: clean (grey) and added by Lustre (amber)
        gg.setFont (legendFont (9.5f, false));
        float x = r.getRight();
        auto key = [&] (const String& text, Colour c)
        {
            const float tw = GlyphArrangement::getStringWidth (gg.getCurrentFont(), text) + 4.0f;
            x -= tw;
            gg.setColour (kLegendDim);
            gg.drawText (text, Rectangle<float> (x, 6.0f, tw, 16.0f), Justification::centredRight, false);
            x -= 20.0f;
            gg.setColour (c);
            gg.fillRect (x, 13.5f, 14.0f, 2.0f);
            x -= 16.0f;
        };
        key ("added by Lustre", kAmber);
        key ("clean", kGreyLine);

        // grid: every 20 dB, decades and their 2 / 5 steps
        gg.setFont (legendFont (8.5f, false));
        for (float db = 0.0f; db >= kMinDb; db -= 20.0f)
        {
            const float y = yFor (db);
            gg.setColour (kLegend.withAlpha (db == 0.0f ? 0.16f : 0.09f));
            gg.fillRect (r.getX(), y - 0.5f, r.getWidth(), 1.0f);
            gg.setColour (kLegendDim.withAlpha (0.8f));
            gg.drawText (String ((int) db), Rectangle<float> (0.0f, y - 7.0f, r.getX() - 8.0f, 14.0f), Justification::centredRight, false);
        }
        for (double dec = 10.0; dec <= 10000.0; dec *= 10.0)
            for (int m = 1; m <= 9; ++m)
            {
                const double f = dec * m;
                if (f < kFLo || f > kFHi) continue;
                const bool labelled = m == 1 || m == 2 || m == 5;
                gg.setColour (kLegend.withAlpha (labelled ? 0.09f : 0.035f));
                gg.fillRect (xFor (f) - 0.5f, r.getY(), 1.0f, r.getHeight());
                if (labelled && f > kFLo)
                {
                    gg.setColour (kLegendDim.withAlpha (0.8f));
                    const String t = f >= 1000.0 ? String ((int) (f / 1000.0)) + "k" : String ((int) f);
                    gg.drawText (t, Rectangle<float> (xFor (f) - 20.0f, r.getBottom() + 4.0f, 40.0f, 14.0f), Justification::centred, false);
                }
            }
        gg.setColour (kLegendDim.withAlpha (0.8f));
        gg.drawText ("20k", Rectangle<float> (xFor (kFHi) - 20.0f, r.getBottom() + 4.0f, 40.0f, 14.0f), Justification::centred, false);
    }
    g.drawImage (grid, getLocalBounds().toFloat());

    const auto r = plotArea();
    Graphics::ScopedSaveState s (g);
    g.reduceClipRegion (r.toNearestInt().expanded (1, 0));
    auto curve = [&] (const std::array<float, kPoints>& db)
    {
        Path p;
        for (int i = 0; i < kPoints; ++i)
        {
            const float x = xFor (pointHz (i)), y = yFor (db[(size_t) i]);
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        return p;
    };
    const Path add = curve (dbAdd), out = curve (dbOut);
    {
        Path fill (add);
        fill.lineTo (r.getRight(), r.getBottom() + 1.0f);
        fill.lineTo (r.getX(), r.getBottom() + 1.0f);
        fill.closeSubPath();
        g.setGradientFill (ColourGradient (kAmber.withAlpha (0.20f), 0.0f, r.getY(), kAmber.withAlpha (0.02f), 0.0f, r.getBottom(), false));
        g.fillPath (fill);
    }
    g.setColour (kGreyLine.withAlpha (0.85f));
    g.strokePath (out, PathStrokeType (1.3f, PathStrokeType::curved, PathStrokeType::rounded));
    g.setColour (kAmber);
    g.strokePath (add, PathStrokeType (1.6f, PathStrokeType::curved, PathStrokeType::rounded));
}

// =============================================================================
HarmonicsDrawer::HarmonicsDrawer (LustreAudioProcessor& p) : proc (p), view (p)
{
    addAndMakeVisible (view);
    setRepaintsOnMouseActivity (false);
    setTooltip ("Harmonics: the signal clean and what Lustre's saturation adds to it, live (before the Blend and the output trim)");
    const bool open = proc.analysisOpen.load();
    amount = target = open ? 1.0f : 0.0f;
    view.setRunning (open);
}

void HarmonicsDrawer::place (int x, int width, int editorHeight)
{
    baseX = x; baseW = width; editorH = editorHeight;
    applyPosition();
    view.setBounds (panelArea().reduced (5, 0).withTrimmedTop (5));
}

void HarmonicsDrawer::applyPosition()
{
    const int y = editorH - kTabH - roundToInt (amount * (float) kOpenHeight);
    setBounds (baseX, y, baseW, kTabH + kOpenHeight);
}

void HarmonicsDrawer::setOpen (bool open, bool animate)
{
    const float t = open ? 1.0f : 0.0f;
    if (t == target && (! animate || amount == t)) return;
    target = t;
    proc.analysisOpen = open;
    view.setRunning (open);
    if (animate)
    {
        from = amount;
        animStart = Time::getMillisecondCounterHiRes();
        startTimerHz (60);
    }
    else
    {
        amount = target;
        applyPosition();
    }
    repaint (tabArea());
}

void HarmonicsDrawer::timerCallback()
{
    const double t = jlimit (0.0, 1.0, (Time::getMillisecondCounterHiRes() - animStart) / 180.0);
    const float e = 1.0f - (float) std::pow (1.0 - t, 3.0);   // ease out
    amount = from + (target - from) * e;
    applyPosition();
    if (t >= 1.0) stopTimer();
}

bool HarmonicsDrawer::hitTest (int x, int y)
{
    return tabArea().contains (x, y) || (amount > 0.0f && panelArea().contains (x, y));
}

void HarmonicsDrawer::mouseUp (const MouseEvent& e)
{
    if (tabArea().contains (e.getPosition()) && ! e.mouseWasDraggedSinceMouseDown())
        setOpen (! isOpen(), true);
}

void HarmonicsDrawer::paint (Graphics& g)
{
    const auto panel = panelArea().toFloat();
    const auto tab = tabArea().toFloat();
    const Colour line = kLegend.withAlpha (0.45f);

    // the drawer: dark, rounded top corners, white outline like the panel's sections
    Path body;
    body.addRoundedRectangle (panel.getX() + 0.5f, panel.getY() + 0.5f, panel.getWidth() - 1.0f, panel.getHeight() + 8.0f, 6.0f, 6.0f, true, true, false, false);
    g.setColour (kPanelBg);
    g.fillPath (body);
    g.setColour (line);
    g.strokePath (body, PathStrokeType (1.0f));

    // the tab, joined to the drawer's top edge
    Path t;
    t.addRoundedRectangle (tab.getX() + 0.5f, tab.getY() + 0.5f, tab.getWidth() - 1.0f, tab.getHeight() + 1.0f, 5.0f, 5.0f, true, true, false, false);
    const bool over = isMouseOver (true) && tabArea().contains (getMouseXYRelative());
    g.setColour (over ? kPanelBg.brighter (0.12f) : kPanelBg);
    g.fillPath (t);
    g.setColour (line);
    g.strokePath (t, PathStrokeType (1.0f));
    g.setColour (over ? kPanelBg.brighter (0.12f) : kPanelBg);   // open the outline under the tab
    g.fillRect (tab.getX() + 1.0f, panel.getY() - 0.5f, tab.getWidth() - 2.0f, 2.0f);

    // chevron: up when closed, down when open
    const float cx = tab.getCentreX(), cy = tab.getCentreY() + 1.0f, w = 9.0f, h = 3.5f;
    const float dir = isOpen() ? 1.0f : -1.0f;
    Path c;
    c.startNewSubPath (cx - w, cy - dir * h);
    c.lineTo (cx, cy + dir * h);
    c.lineTo (cx + w, cy - dir * h);
    g.setColour (kLegend.withAlpha (over ? 1.0f : 0.8f));
    g.strokePath (c, PathStrokeType (1.6f, PathStrokeType::curved, PathStrokeType::rounded));
}
