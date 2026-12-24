#include "PluginEditor.h"
#if LUSTRE_UI_ASSETS
 #include "LustreUiAssets.h"
#endif

using namespace juce;

namespace
{
    constexpr int kW = 1100, kH = 420;
    const Colour kLegend   { 0xfff3f2ee };   // white screen print on black paint
    const Colour kLegendDim{ 0xffb4b3ae };
    const Colour kCapRed   { 0xff9c1d1c };   // anodized caps: red = gain
    const Colour kCapNavy  { 0xff1b2a52 };   //            dark blue = parameter / Blue Cashmere
    const Colour kCapCream { 0xffe6e1d3 };   //            cream = Harmonics
    const Colour kCapBlack { 0xff1d1d1f };
    const Colour kAnoSilver{ 0xffaeb1b5 };   // natural (clear) anodized aluminium
    const Colour kRed      { 0xffe2352b };
    const Colour kBlue     { 0xff2f7bff };
    const Colour kPurple   { 0xffa04dff };
    const Colour kAmber    { 0xffffa21f };
    const Colour kGreen    { 0xff3ee05a };


    void engrave (Graphics& g, const String& text, Rectangle<float> r, float size,
                  Justification j = Justification::centred, Colour c = kLegend, bool bold = true)
    {
        Font f (FontOptions (size, bold ? Font::bold : Font::plain));
        f.setExtraKerningFactor (0.12f);
        g.setFont (f);
        g.setColour (Colours::black.withAlpha (0.35f));
        g.drawText (text, r.translated (0.0f, 1.0f), j, false);
        g.setColour (c);
        g.drawText (text, r, j, false);
    }

    void drawVignette (Graphics& g)   // subtle darkening towards the corners, for depth
    {
        g.setGradientFill (ColourGradient (Colours::transparentBlack, kW * 0.5f, kH * 0.45f, Colours::black.withAlpha (0.22f), 0, 0, true));
        g.fillRect (0, 0, kW, kH);
    }

    void drawScrew (Graphics& g, juce::Point<float> c, float r, float angle)
    {
        g.setColour (Colours::black.withAlpha (0.5f));
        g.fillEllipse (Rectangle<float> (r * 2.2f, r * 2.2f).withCentre (c.translated (0.6f, 1.2f)));
        ColourGradient grad (Colour (0xffe9e9e9), c.x - r, c.y - r, Colour (0xff6f6f6f), c.x + r, c.y + r, true);
        g.setGradientFill (grad);
        g.fillEllipse (Rectangle<float> (r * 2, r * 2).withCentre (c));
        g.setColour (Colour (0xff3a3a3a));
        g.drawEllipse (Rectangle<float> (r * 2, r * 2).withCentre (c), 0.8f);
        Path slot;
        slot.addRectangle (-r * 0.8f, -r * 0.14f, r * 1.6f, r * 0.28f);
        slot.addRectangle (-r * 0.14f, -r * 0.8f, r * 0.28f, r * 1.6f);
        g.setColour (Colour (0xff2a2a2a));
        g.fillPath (slot, AffineTransform::rotation (angle).translated (c));
    }
}

// =============================================================================
namespace
{
    // Geometry of the rendered images (see Tools/ui/render_assets.py). Raised parts are drawn in a slight
    // oblique view: their top face sits higher in the image than their base, so a sliver of side shows below.
    constexpr float kKnobImgSize = 512.0f, kKnobImgFace = 360.0f;     // knob: top face (centred in the frame) diameter
    constexpr float kButtonImgSize = 256.0f, kButtonImgHole = 200.0f, kButtonImgCap = 176.0f;
    constexpr float kButtonLiftUp = 21.0f, kButtonLiftDown = 1.3f;    // cap face centre above the hole centre (px in 256)
    constexpr float kLedPanelImgSize = 128.0f, kLedPanelImgLens = 40.0f;   // panel LED: lens diameter in the frame
    constexpr float kLedButtonImgSize = 256.0f, kLedButtonImgBezel = 200.0f, kLedButtonImgLens = 184.0f;
    constexpr float kLensLiftUp = 23.0f, kLensLiftDown = 2.25f;       // lens face centre above the bezel centre

    // LED colours used in the UI -> rendered image names
    String ledName (Colour c)
    {
        if (c == kRed) return "red";
        if (c == kGreen) return "green";
        if (c == kAmber) return "amber";
        if (c == kBlue) return "blue";
        if (c == kPurple) return "purple";
        return {};
    }

    // Halves an ARGB image (2x2 box average of premultiplied pixels).
    Image halve (const Image& src)
    {
        const int w = jmax (1, src.getWidth() / 2), h = jmax (1, src.getHeight() / 2);
        Image dst (Image::ARGB, w, h, false);
        const Image::BitmapData s (src, Image::BitmapData::readOnly);
        Image::BitmapData d (dst, Image::BitmapData::writeOnly);
        for (int y = 0; y < h; ++y)
        {
            const uint8* r0 = s.getLinePointer (jmin (2 * y, s.height - 1));
            const uint8* r1 = s.getLinePointer (jmin (2 * y + 1, s.height - 1));
            uint8* o = d.getLinePointer (y);
            for (int x = 0; x < w; ++x)
            {
                const int x0 = jmin (2 * x, s.width - 1) * 4, x1 = jmin (2 * x + 1, s.width - 1) * 4;
                for (int k = 0; k < 4; ++k)
                    o[x * 4 + k] = (uint8) ((r0[x0 + k] + r0[x1 + k] + r1[x0 + k] + r1[x1 + k] + 2) >> 2);
            }
        }
        return dst;
    }

    // High-quality resize for a one-off: halve while the image is more than twice the target, then resample.
    Image resizedFor (Image img, int w, int h)
    {
        img = img.convertedToFormat (Image::ARGB);
        while (img.getWidth() >= 2 * w && img.getHeight() >= 2 * h)
            img = halve (img);
        if (img.getWidth() == w && img.getHeight() == h) return img;
        Image out (Image::ARGB, w, h, true);
        Graphics g (out);
        g.setImageResamplingQuality (Graphics::highResamplingQuality);
        g.drawImage (img, Rectangle<float> ((float) w, (float) h), RectanglePlacement::stretchToFit);
        return out;
    }
}

UiImages::UiImages()
{
   #if LUSTRE_UI_ASSETS
    for (int i = 0; i < LustreUi::namedResourceListSize; ++i)
    {
        int size = 0;
        if (auto* data = LustreUi::getNamedResource (LustreUi::namedResourceList[i], size))
            sources[File::createFileWithoutCheckingPath (LustreUi::getNamedResourceOriginalFilename (LustreUi::namedResourceList[i]))
                        .getFileNameWithoutExtension()] = { data, size };
    }
   #endif
}

bool UiImages::draw (Graphics& g, const String& name, Rectangle<float> dest, float opacity)
{
    const auto src = sources.find (name);
    if (src == sources.end() || dest.isEmpty()) return false;
    // snap to the physical pixel grid, so the cached copy lands 1:1
    const float sc = jmax (0.25f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const float x0 = std::round (dest.getX() * sc), y0 = std::round (dest.getY() * sc);
    const int pw = jmax (1, roundToInt (dest.getWidth() * sc)), ph = jmax (1, roundToInt (dest.getHeight() * sc));
    const String key = name + "@" + String (pw) + "x" + String (ph);
    auto it = scaled.find (key);
    if (it == scaled.end() && liveResizes > 0)   // mid-drag: stretch the closest size we have
    {
        auto best = scaled.end();
        for (auto i = scaled.begin(); i != scaled.end(); ++i)
            if (i->first.upToLastOccurrenceOf ("@", false, false) == name
                && (best == scaled.end() || std::abs (i->second.img.getWidth() - pw) < std::abs (best->second.img.getWidth() - pw)))
                best = i;
        if (best != scaled.end())
        {
            best->second.lastUse = ++useTick;
            Graphics::ScopedSaveState ss (g);
            g.setImageResamplingQuality (Graphics::mediumResamplingQuality);
            if (opacity < 1.0f) g.setOpacity (jlimit (0.0f, 1.0f, opacity));
            g.drawImage (best->second.img, dest, RectanglePlacement::stretchToFit);
            return true;
        }
    }
    if (it == scaled.end())
    {
        auto img = ImageFileFormat::loadFrom (src->second.data, (size_t) src->second.size);   // not kept
        if (! img.isValid()) return false;
        img = resizedFor (img, pw, ph);
        if (auto f = finishers.find (name); f != finishers.end()) { img = img.createCopy(); f->second (img); }
        scaled[key] = Scaled { img, 0, sc };
        evict();
        it = scaled.find (key);
    }
    it->second.lastUse = ++useTick;
    Graphics::ScopedSaveState ss (g);
    g.setImageResamplingQuality (Graphics::mediumResamplingQuality);
    if (opacity < 1.0f) g.setOpacity (jlimit (0.0f, 1.0f, opacity));
    g.drawImage (it->second.img, Rectangle<float> (x0 / sc, y0 / sc, (float) pw / sc, (float) ph / sc), RectanglePlacement::stretchToFit);
    return true;
}

void UiImages::evict()
{
    constexpr size_t kBudget = 64u << 20;   // one editor at 2x on a Retina screen needs about 34 MB
    while (cachedBytes() > kBudget && scaled.size() > 1)
    {
        auto oldest = scaled.end();
        for (auto i = scaled.begin(); i != scaled.end(); ++i)
            if (i->second.lastUse > 0 && (oldest == scaled.end() || i->second.lastUse < oldest->second.lastUse)) oldest = i;
        if (oldest == scaled.end()) break;   // only the image just made is left: keep it
        scaled.erase (oldest);
    }
}

void UiImages::keepOnlyLatestScale()
{
    auto latest = scaled.end();
    for (auto i = scaled.begin(); i != scaled.end(); ++i)
        if (latest == scaled.end() || i->second.lastUse > latest->second.lastUse) latest = i;
    if (latest == scaled.end()) return;
    const float keep = latest->second.scale;
    for (auto i = scaled.begin(); i != scaled.end();)
        i = std::abs (i->second.scale - keep) > 1.0e-3f ? scaled.erase (i) : std::next (i);
}

size_t UiImages::cachedBytes() const
{
    size_t n = 0;
    for (auto& [k, e] : scaled) n += (size_t) e.img.getWidth() * (size_t) e.img.getHeight() * 4;
    return n;
}

bool AnalogLookAndFeel::drawLed (Graphics& g, Colour colour, juce::Point<float> c, float lensDiameter, float level) const
{
    const String n = "led_panel_" + ledName (colour);
    if (ledName (colour).isEmpty() || ! images->has (n + "_off") || ! images->has (n + "_on")) return false;
    const float sz = kLedPanelImgSize / kLedPanelImgLens * lensDiameter;
    const auto r = Rectangle<float> (sz, sz).withCentre (c);
    images->draw (g, n + "_off", r);
    if (level > 0.003f) images->draw (g, n + "_on", r, level);
    return true;
}

AnalogLookAndFeel::AnalogLookAndFeel()
{
    setColour (BubbleComponent::backgroundColourId, Colour (0xff15161a));
    setColour (BubbleComponent::outlineColourId, Colour (0xff55585e));
    setColour (TooltipWindow::textColourId, kLegend);
}

// Knobs: a solid, colour-coded cap
// (red = gain, dark blue = parameter, cream = harmonics) with a white pointer line, inside a
// dense printed scale (one tick per detent).
void AnalogLookAndFeel::drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos,
                                          float startAngle, float endAngle, Slider& s)
{
    const auto bounds = Rectangle<float> ((float) x, (float) y, (float) w, (float) h);
    const auto c = bounds.getCentre();
    const int ticks = (int) s.getProperties().getWithDefault ("ticks", 11);
    const bool isSwitch = (bool) s.getProperties().getWithDefault ("switch", false);
    const Colour cap = Colour::fromString (s.getProperties().getWithDefault ("accent", "ff202020").toString());
    const float tickSpace = isSwitch ? 6.0f : jmax (15.0f, w * 0.13f);   // gap between cap and scale
    const float rScale = jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f - 2.0f;
    const float r = rScale - tickSpace;                       // knob radius
    const float angle = startAngle + pos * (endAngle - startAngle);

    // ---- printed scale: one tick per detent, every 5th a little longer --------------
    if (! isSwitch)
        for (int i = 0; i < ticks; ++i)
        {
            const float a = startAngle + (float) i / (float) jmax (1, ticks - 1) * (endAngle - startAngle);
            const bool major = ticks <= 13 || i % 5 == 0 || i == ticks - 1;
            const float r0 = rScale - 8.0f, r1 = major ? rScale : rScale - 2.5f;
            g.setColour (kLegend.withAlpha (major ? 0.95f : 0.75f));
            g.drawLine ({ c.getPointOnCircumference (r0, a), c.getPointOnCircumference (r1, a) }, major ? 1.5f : 1.1f);
        }

    // ---- the cap: a rendered image if there is one (static, so its lighting never turns) ------
    const String capName = s.getProperties().getWithDefault ("capImg", "").toString();
    const float capSz = kKnobImgSize * (2.0f * r / kKnobImgFace);
    if (capName.isNotEmpty() && images->draw (g, "knob_" + capName, Rectangle<float> (capSz, capSz).withCentre (c)))
    {
    }
    else
    {
    // ---- anodized aluminium cylinder, seen from the front: shadow, a sliver of its side, the face
    const float lift = jmax (2.0f, r * 0.07f);                 // how much of the side shows below the face
    {
        Path sh; sh.addEllipse (Rectangle<float> (r * 2, r * 2).withCentre (c.translated (0, lift + 2.0f)));
        DropShadow (Colours::black.withAlpha (0.9f), (int) (r * 0.5f), { 0, 3 }).drawForPath (g, sh);
    }
    auto face = Rectangle<float> (r * 2, r * 2).withCentre (c);
    {   // side: the same anodized colour, darker, with a satin highlight on the left
        auto sideR = face.translated (0, lift);
        g.setGradientFill (ColourGradient (cap.darker (0.9f), sideR.getX(), sideR.getCentreY(),
                                           cap.darker (1.6f), sideR.getRight(), sideR.getCentreY(), false));
        g.fillEllipse (sideR);
        g.setColour (Colours::black.withAlpha (0.8f));
        g.drawEllipse (sideR, 1.0f);
    }
    // face: matte anodized colour, lit from the upper left
    {
        ColourGradient fg (cap.brighter (0.22f), face.getX() + r * 0.3f, face.getY() + r * 0.2f,
                           cap.darker (0.45f), face.getRight() - r * 0.2f, face.getBottom(), false);
        fg.addColour (0.5, cap);
        g.setGradientFill (fg);
        g.fillEllipse (face);
    }
    {   // fine concentric machining rings (anodizing keeps the turned texture)
        Graphics::ScopedSaveState ss (g);
        Path clip; clip.addEllipse (face); g.reduceClipRegion (clip);
        for (float k = 0.06f; k < 0.92f; k += isSwitch ? 0.09f : 0.035f)
        {
            const float rr = r * k;
            g.setColour ((std::fmod (k * 97.0f, 2.0f) < 1.0f ? Colours::white : Colours::black).withAlpha (0.035f));
            g.drawEllipse (Rectangle<float> (rr * 2, rr * 2).withCentre (c), 0.7f);
        }
        // satin sheen band across the face
        Path sheen; sheen.addEllipse (face.reduced (r * 0.12f).translated (-r * 0.18f, -r * 0.22f));
        g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.07f), face.getX(), face.getY(),
                                           Colours::transparentWhite, c.x, c.y, false));
        g.fillPath (sheen);
    }
    {   // polished chamfer: a bright, slightly desaturated ring at the edge, brightest at the top left
        const float cw = jmax (1.6f, r * 0.07f);
        ColourGradient ch (cap.withMultipliedSaturation (0.55f).brighter (1.1f), face.getX(), face.getY(),
                           cap.darker (0.6f), face.getRight(), face.getBottom(), false);
        g.setGradientFill (ch);
        g.drawEllipse (face.reduced (cw * 0.5f), cw);
        g.setColour (Colours::black.withAlpha (0.7f));
        g.drawEllipse (face, 0.8f);
    }

    }

    // ---- pointer: an engraved white line from near the centre to the edge --------------
    {
        const float pw = isSwitch ? 2.2f : jmax (2.4f, r * 0.085f);
        Path p;
        p.addRoundedRectangle (-pw * 0.5f, -r * 0.90f, pw, r * (isSwitch ? 0.58f : 0.55f), pw * 0.5f);
        g.setColour (Colours::black.withAlpha (0.4f));
        g.fillPath (p, AffineTransform::rotation (angle).translated (c.translated (0.0f, 0.7f)));
        g.setColour (Colour (0xfffbfaf6));
        g.fillPath (p, AffineTransform::rotation (angle).translated (c));
    }
}

// Push buttons, latching: pushed in = on. A raised button shows a sliver of its side below its face
// (the rendered images are a slight oblique view); pushed in it sits almost flush.
//  - lit buttons: the whole button is a frosted lens straight out of a thin bezel
//  - plain buttons (Link): a natural anodized aluminium cap in a panel hole
void AnalogLookAndFeel::drawToggleButton (Graphics& g, ToggleButton& b, bool highlighted, bool down)
{
    auto bounds = b.getLocalBounds().toFloat();
    const bool on = b.getToggleState();
    const bool pressed = on || down;
    const Colour cap = Colour::fromString (b.getProperties().getWithDefault ("anodize", "ffb9bbbe").toString());
    const Colour led = Colour::fromString (b.getProperties().getWithDefault ("led", "00000000").toString());
    const float d = jmin (bounds.getWidth(), bounds.getHeight()) - 12.0f;
    const auto c = bounds.getCentre();

    if (led.getAlpha() > 0)
    {
        const String n = "led_button_" + ledName (led) + (on ? "_on_down" : (down ? "_off_down" : "_off_up"));
        const float k = d / kLedButtonImgBezel;   // image px -> component px
        const float sz = kLedButtonImgSize * k;
        if (images->draw (g, n, Rectangle<float> (sz, sz).withCentre (c)))
        {
            const float lens = kLedButtonImgLens * k;
            const auto face = Rectangle<float> (lens, lens).withCentre (c.translated (0.0f, -(pressed ? kLensLiftDown : kLensLiftUp) * k));
            if (down || highlighted)   // held: the lens darkens a touch; hover: a faint sheen
            {
                g.setColour (down ? Colours::black.withAlpha (0.18f) : Colours::white.withAlpha (0.05f));
                g.fillEllipse (face);
            }
            return;
        }
    }

    float rc; juce::Point<float> cc;   // cap radius and centre (for the procedural LED)
    const float bk = d / kButtonImgHole;
    if (led.getAlpha() == 0 && images->draw (g, pressed ? "button_down" : "button_up",
                                             Rectangle<float> (kButtonImgSize * bk, kButtonImgSize * bk).withCentre (c)))
    {   // rendered button: hole + cap, up or pushed in
        rc = 0.5f * kButtonImgCap * bk;
        cc = c.translated (0.0f, -(pressed ? kButtonLiftDown : kButtonLiftUp) * bk);
        if (down || highlighted)
        {
            g.setColour (down ? Colours::black.withAlpha (0.12f) : Colours::white.withAlpha (0.05f));
            g.fillEllipse (Rectangle<float> (rc * 2, rc * 2).withCentre (cc));
        }
        return;
    }
    else
    {
    // panel hole with a dark gap around the cap
    auto hole = Rectangle<float> (d, d).withCentre (c);
    g.setColour (Colour (0xff030303));
    g.fillEllipse (hole);
    g.setColour (Colours::white.withAlpha (0.12f));
    g.drawEllipse (hole.translated (0, 0.8f), 0.8f);

    // cap: pressed in = a touch smaller, lower and darker, with the gap shadowed
    rc = d * 0.5f - (pressed ? 3.4f : 2.6f);
    cc = c.translated (0.0f, pressed ? 0.8f : -0.6f);
    auto face = Rectangle<float> (rc * 2, rc * 2).withCentre (cc);
    if (! pressed)
    {
        Path sh; sh.addEllipse (face.translated (0, 2.0f));
        DropShadow (Colours::black.withAlpha (0.85f), 4, { 0, 1 }).drawForPath (g, sh);
    }
    const Colour base = pressed ? cap.darker (0.25f) : cap;
    ColourGradient fg (base.brighter (0.35f), face.getX() + rc * 0.3f, face.getY() + rc * 0.2f,
                       base.darker (0.55f), face.getRight(), face.getBottom(), false);
    fg.addColour (0.5, base);
    g.setGradientFill (fg);
    g.fillEllipse (face);
    {   // machining rings
        Graphics::ScopedSaveState ss (g);
        Path clip; clip.addEllipse (face); g.reduceClipRegion (clip);
        for (float k = 0.1f; k < 0.95f; k += 0.06f)
        {
            const float rr = rc * k;
            g.setColour ((std::fmod (k * 53.0f, 2.0f) < 1.0f ? Colours::white : Colours::black).withAlpha (0.05f));
            g.drawEllipse (Rectangle<float> (rr * 2, rr * 2).withCentre (cc), 0.6f);
        }
    }
    {   // chamfer
        ColourGradient ch (base.withMultipliedSaturation (0.5f).brighter (1.0f), face.getX(), face.getY(),
                           base.darker (0.8f), face.getRight(), face.getBottom(), false);
        g.setGradientFill (ch);
        g.drawEllipse (face.reduced (0.9f), 1.8f);
        g.setColour (Colours::black.withAlpha (0.75f));
        g.drawEllipse (face, 0.8f);
    }
    if (pressed)   // the gap closes into shadow when the cap is pushed in
    {
        g.setColour (Colours::black.withAlpha (0.45f));
        g.drawEllipse (face.expanded (1.2f), 1.6f);
    }
    if (highlighted)
    {
        g.setColour (Colours::white.withAlpha (0.06f));
        g.fillEllipse (face);
    }
    }

    // LED in the cap
    if (led.getAlpha() > 0)
    {
        const float lr = jmax (3.0f, rc * (float) b.getProperties().getWithDefault ("ledSize", 0.24f));
        auto l = Rectangle<float> (lr * 2, lr * 2).withCentre (cc);
        if (on)
        {
            g.setColour (led.withAlpha (0.35f));
            g.fillEllipse (l.expanded (lr * 0.9f));
        }
        g.setColour (Colour (0xff050505));
        g.fillEllipse (l.expanded (1.2f));
        g.setColour (on ? led.brighter (0.4f) : led.darker (3.4f));
        g.fillEllipse (l);
        g.setColour (Colours::white.withAlpha (on ? 0.45f : 0.12f));
        g.fillEllipse (l.reduced (lr * 0.55f).translated (-lr * 0.2f, -lr * 0.25f));
    }
}

// =============================================================================
// "Mono", handwritten: one continuous pen stroke (y down, baseline at 34), slanted a little.
ScribbleToggle::ScribbleToggle (const String& name) : ToggleButton (name)
{
    Path& p = stroke;
    p.startNewSubPath (3, 34);
    p.cubicTo (5, 26, 6, 14, 9, 6);          // M: left stem up
    p.cubicTo (11, 12, 13, 22, 16, 28);      //    down into the valley
    p.cubicTo (19, 20, 21, 12, 24, 6);       //    up to the second peak
    p.cubicTo (25, 14, 26, 24, 27, 33);      //    right stem down
    p.cubicTo (28, 35, 31, 33, 33, 29);      //    joining stroke
    p.cubicTo (34, 24, 37, 20, 40, 20);      // o
    p.cubicTo (44, 20, 46, 25, 45, 29);
    p.cubicTo (44, 33, 39, 35, 37, 33);
    p.cubicTo (34, 30, 36, 22, 40, 21);
    p.cubicTo (43, 20, 46, 22, 49, 22);      //    joining stroke
    p.cubicTo (50, 25, 51, 30, 51, 34);      // n: stem
    p.cubicTo (51, 30, 51, 28, 52, 26);
    p.cubicTo (54, 19, 61, 18, 61, 25);      //    arch
    p.cubicTo (61, 29, 60, 33, 63, 34);
    p.cubicTo (65, 35, 67, 32, 68, 29);      //    joining stroke
    p.cubicTo (69, 24, 72, 20, 75, 20);      // o
    p.cubicTo (79, 20, 81, 25, 80, 29);
    p.cubicTo (79, 33, 74, 35, 72, 33);
    p.cubicTo (69, 30, 71, 22, 75, 21);
    p.cubicTo (78, 20, 81, 21, 85, 18);      //    flourish
    setClickingTogglesState (true);
    setMouseCursor (MouseCursor::PointingHandCursor);
    setTooltip ("Mono: sums left and right, (L+R)/2, before the Cashmere");
}

void ScribbleToggle::paintButton (Graphics& g, bool highlighted, bool)
{
    const bool on = getToggleState();
    auto area = getLocalBounds().toFloat().reduced (4.0f);
    const auto box = stroke.getBounds();
    const float sc = jmin (area.getWidth() / (box.getWidth() + 8.0f), area.getHeight() / (box.getHeight() + 4.0f));
    const auto t = AffineTransform::translation (-box.getCentreX(), -box.getCentreY())
                       .sheared (-0.18f, 0.0f).scaled (sc).translated (area.getCentre());
    Path ink (stroke);
    ink.applyTransform (t);
    PathStrokeType pen (jmax (1.6f, 2.3f * sc), PathStrokeType::curved, PathStrokeType::rounded);
    const Colour chalk (0xfff5f3ec);
    if (on)   // a soft halo, as if the ink catches the light
        for (auto [w, alpha] : { std::pair { 3.4f, 0.025f }, { 2.5f, 0.035f }, { 1.8f, 0.05f } })
        {
            g.setColour (chalk.withAlpha (alpha));
            g.strokePath (ink, PathStrokeType (pen.getStrokeThickness() * w, PathStrokeType::curved, PathStrokeType::rounded));
        }
    g.setColour (chalk.withAlpha (on ? 0.96f : (highlighted ? 0.45f : 0.30f)));
    g.strokePath (ink, pen);
}

// -----------------------------------------------------------------------------
CalibrationLabel::CalibrationLabel (RangedAudioParameter& p)
    : param (p), attachment (p, [this] (float v)
      {
          value = v;
          setTitle ("Calibration, " + String (roundToInt (v)) + " dBFS");
          repaint();
      }, nullptr)
{
    attachment.sendInitialUpdate();
    setWantsKeyboardFocus (true);
    setMouseCursor (MouseCursor::PointingHandCursor);
    setTooltip ("Calibration: the input level (dBFS) that counts as 0 VU. Lower = the Cashmere is hit harder; the output "
                "level stays the same. -20 dBFS is neutral (0 dBFS = +24 dBu). Click for the list, scroll to step, "
                "double-click for neutral");
}

void CalibrationLabel::set (float v)
{
    v = jlimit (-30.0f, -10.0f, (float) std::round (v));
    if (v != value) attachment.setValueAsCompleteGesture (v);
}

void CalibrationLabel::paint (Graphics& g)
{
    const bool hot = isMouseOver() || hasKeyboardFocus (false);
    if (hasKeyboardFocus (false))
    {
        g.setColour (kLegend);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 2.0f, 1.0f);
    }
    const bool neutral = std::abs (value - LustreAudioProcessor::kCalNeutral) < 0.5f;
    const Colour c = neutral ? kLegend.withAlpha (hot ? 0.95f : 0.62f) : Colour (0xffffb347).withAlpha (hot ? 1.0f : 0.85f);
    const String text = "0 VU = " + String (roundToInt (value)).replace ("-", String::charToString (0x2212)) + " dBFS";
    auto r = getLocalBounds().toFloat();
    engrave (g, text, r.withTrimmedRight (10.0f), 9.5f, Justification::centred, c);
    // a small caret: it's a menu
    const float w = GlyphArrangement::getStringWidth (Font (FontOptions (9.5f, Font::bold)).withExtraKerningFactor (0.12f), text);
    const float x = r.getCentreX() - 5.0f + w * 0.5f + 5.0f, y = r.getCentreY();
    Path tri; tri.addTriangle (x, y - 1.5f, x + 5.0f, y - 1.5f, x + 2.5f, y + 1.5f);
    g.setColour (c); g.fillPath (tri);
}

void CalibrationLabel::mouseDown (const MouseEvent& e)
{
    if (e.getNumberOfClicks() == 1) showMenu();
}

bool CalibrationLabel::keyPressed (const KeyPress& key)
{
    if (key == KeyPress::returnKey || key == KeyPress::spaceKey) showMenu();
    else if (key == KeyPress::upKey || key == KeyPress::rightKey) set (value + 1);
    else if (key == KeyPress::downKey || key == KeyPress::leftKey) set (value - 1);
    else if (key == KeyPress::homeKey) set (LustreAudioProcessor::kCalNeutral);
    else return false;
    return true;
}

void CalibrationLabel::showMenu()
{
    PopupMenu m;
    m.addSectionHeader ("Calibration: input level at 0 VU");
    for (int v = -30; v <= -10; v += 2)
    {
        const float drive = LustreAudioProcessor::kCalNeutral - (float) v;
        String t = "0 VU = " + String (v) + " dBFS";
        t << (v == (int) LustreAudioProcessor::kCalNeutral ? "   (neutral)" : "   (" + String (drive > 0 ? "+" : "") + String (roundToInt (drive)) + " dB drive)");
        m.addItem (t, true, roundToInt (value) == v, [self = Component::SafePointer<CalibrationLabel> (this), v] { if (self) self->set ((float) v); });
    }
    if (roundToInt (value) % 2 != 0)
        m.addItem ("0 VU = " + String (roundToInt (value)) + " dBFS", true, true, [] {});
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (this));
}

void CalibrationLabel::mouseDoubleClick (const MouseEvent&) { set (LustreAudioProcessor::kCalNeutral); }

void CalibrationLabel::mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w)
{
    wheelAcc += (w.isReversed ? -w.deltaY : w.deltaY) * 8.0f;
    while (std::abs (wheelAcc) >= 1.0f)   // up = hotter (a lower 0 VU level)
    {
        const float step = wheelAcc > 0 ? -1.0f : 1.0f;
        wheelAcc += step;
        set (value + step);
    }
}

// =============================================================================
// -----------------------------------------------------------------------------
InputMeter::InputMeter()
{
    setTooltip ("Input level after the trim (peak, dBFS). Green: clean. Amber from where the saturation begins (0.1 % THD), "
                "red from where it is clearly driven (1 %), for the current settings: the earliest of 100 Hz, 1 kHz and 5 kHz");
}

void InputMeter::setPeak (float db)
{
    const float prevL = lvl, prevH = hold;
    lvl = db > lvl ? db : jmax (db, lvl - 0.5f);   // ~15 dB/s release at 30 frames a second
    if (db >= hold) { hold = db; holdTicks = 30; }  // 1 s peak hold
    else if (--holdTicks <= 0) hold = jmax (lvl, hold - 1.0f);
    if (std::abs (lvl - prevL) > 0.05f || std::abs (hold - prevH) > 0.05f) repaint();
}

void InputMeter::setOnset (float b, float d)
{
    if (b == begins && d == driven) return;
    begins = b; driven = d;
    repaint();
}

Rectangle<float> InputMeter::bar() const { return { 4.0f, 7.0f, (float) getWidth() - 8.0f, 10.0f }; }

float InputMeter::xFor (float db) const
{
    const auto b = bar();
    const float w = b.getWidth() / (float) kSegs;
    db = jlimit (-30.0f, 6.0f, db);
    int i = kSegs - 1;
    while (i > 0 && db < segLow (i)) --i;
    const float hi = i + 1 < kSegs ? segLow (i + 1) : 6.0f;
    return b.getX() + w * ((float) i + (db - segLow (i)) / (hi - segLow (i)));
}

void InputMeter::paint (Graphics& g)
{
    const auto b = bar();
    g.setColour (Colour (0xff060607));
    g.fillRoundedRectangle (b.expanded (3.0f, 2.5f), 3.0f);
    g.setColour (Colours::white.withAlpha (0.08f));
    g.drawRoundedRectangle (b.expanded (3.0f, 2.5f).reduced (0.5f), 3.0f, 1.0f);

    const float w = b.getWidth() / (float) kSegs;
    for (int i = 0; i < kSegs; ++i)
    {
        const float lo = segLow (i), hi = i + 1 < kSegs ? segLow (i + 1) : 6.0f, mid = 0.5f * (lo + hi);
        const Colour col = mid >= driven ? kRed : (mid >= begins ? kAmber : kGreen);
        auto seg = Rectangle<float> (b.getX() + w * (float) i + 0.75f, b.getY(), w - 1.5f, b.getHeight());
        const bool lit = lvl > lo;
        const bool held = ! lit && hold > lo && hold <= hi;
        if (lit || held)
        {
            g.setColour (col.withAlpha (0.35f));
            g.fillRoundedRectangle (seg.expanded (1.0f), 1.5f);
            g.setColour (col.brighter (0.3f));
        }
        else
            g.setColour (col.darker (3.2f).withAlpha (0.9f));
        g.fillRoundedRectangle (seg, 1.0f);
    }

    // where the saturation begins (amber) and is clearly driven (red): small marks above the bar
    auto mark = [&] (float db, Colour c)
    {
        if (db > 6.0f) return;
        const float x = xFor (jmax (db, -30.0f));
        Path t;
        t.addTriangle (x - 3.0f, 0.0f, x + 3.0f, 0.0f, x, 4.5f);
        g.setColour (c);
        g.fillPath (t);
    };
    mark (begins, kAmber);
    mark (driven, kRed);

    g.setFont (FontOptions (8.0f, Font::bold));
    g.setColour (kLegendDim);
    for (float db : { -30.0f, -18.0f, -12.0f, -6.0f, 0.0f, 6.0f })
    {
        const String t = db > 0 ? "+" + String ((int) db) : String ((int) db);
        const float x = db >= 6.0f ? b.getRight() : xFor (db);
        const auto r = Rectangle<float> (x - 12.0f, b.getBottom() + 3.0f, 24.0f, 10.0f);
        if (db <= -30.0f)     g.drawText (t, r.withX (x - 3.0f), Justification::centredLeft, false);   // ends: kept inside
        else if (db >= 6.0f)  g.drawText (t, r.withRightX (x + 3.0f), Justification::centredRight, false);
        else                  g.drawText (t, r, Justification::centred, false);
    }
}

void LedMeter::setLevels (float l, float r)
{
    const float in[2] { l, r };
    for (int c = 0; c < 2; ++c)
    {
        // fast attack, ~20 dB/s release (LED meter feel)
        lvl[c] = in[c] > lvl[c] ? in[c] : jmax (in[c], lvl[c] - 0.7f);
        if (in[c] >= hold[c]) { hold[c] = in[c]; holdTicks[c] = 45; }
        else if (--holdTicks[c] <= 0) hold[c] = jmax (lvl[c], hold[c] - 1.0f);
    }
    repaint();
}

void LedMeter::paint (Graphics& g)
{
    static const float thr[16] { -20, -15, -10, -7, -4, -2, 0, 2, 4, 6, 8, 10, 12, 15, 18, 22 };
    auto b = getLocalBounds().toFloat();

    g.setColour (Colour (0xff060607));
    g.fillRoundedRectangle (b, 4.0f);
    g.setColour (Colours::white.withAlpha (0.08f));
    g.drawRoundedRectangle (b.reduced (0.5f), 4.0f, 1.0f);

    auto inner = b.reduced (6.0f, 8.0f);
    const float labelW = 26.0f;
    auto labels = inner.removeFromLeft (labelW);
    const float colW = (inner.getWidth() - 6.0f) * 0.5f;
    const float segH = inner.getHeight() / 16.0f;

    for (int i = 0; i < 16; ++i)
    {
        const float yTop = inner.getBottom() - (float) (i + 1) * segH;
        const Colour col = i >= 14 ? kRed : (i >= 11 ? kAmber : kGreen);
        for (int c = 0; c < 2; ++c)
        {
            auto seg = Rectangle<float> (inner.getX() + (float) c * (colW + 6.0f), yTop + 1.5f, colW, segH - 3.0f);
            const bool lit = lvl[c] >= thr[i];
            const bool held = ! lit && hold[c] >= thr[i] && hold[c] < (i < 15 ? thr[i + 1] : 99.0f);
            if (lit || held)
            {
                g.setColour (col.withAlpha (0.35f));
                g.fillRoundedRectangle (seg.expanded (1.5f), 2.0f);
                g.setColour (col.brighter (0.3f));
            }
            else
                g.setColour (col.darker (3.2f).withAlpha (0.9f));
            g.fillRoundedRectangle (seg, 1.5f);
        }
        if (i % 2 == 0 || i == 15)
        {
            const String t = thr[i] > 0 ? "+" + String ((int) thr[i]) : String ((int) thr[i]);
            g.setFont (FontOptions (9.0f, Font::bold));
            g.setColour (kLegendDim);
            g.drawText (t, Rectangle<float> (labels.getX(), yTop, labelW - 3.0f, segH), Justification::centredRight);
        }
    }
}

// =============================================================================
LustreAudioProcessorEditor::LustreAudioProcessorEditor (LustreAudioProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    ++lnf.images->openEditors;
    setLookAndFeel (&lnf);
    setOpaque (true);
    // the panel's vignette is painted once into its cached copy instead of over everything on every repaint
    lnf.images->setFinisher ("faceplate", [] (Image& img)
    {
        Graphics g (img);
        g.addTransform (AffineTransform::scale ((float) img.getWidth() / (float) kW, (float) img.getHeight() / (float) kH));
        drawVignette (g);
    });

    // cap colours: red = gain, dark blue = parameter; the Cashmere knobs wear their colour
    setupKnob (inputKnob,   ParamIDs::input,     kCapRed,   31, true);
    setupKnob (redKnob,     ParamIDs::red,       kCapRed,   31, true);
    setupKnob (blueKnob,    ParamIDs::blue,      kCapNavy,  31, true);
    setupKnob (harmKnob,    ParamIDs::harmonics, kCapCream, 31, false);
    setupKnob (outputKnob,  ParamIDs::output,    kCapRed,   31, true);
    setupKnob (mixKnob,     ParamIDs::mix,       kCapNavy,  31, false);
    setupKnob (osKnob,      ParamIDs::oversample, kCapBlack, 3, false);
    osKnob.getProperties().set ("switch", true);
    osKnob.setRotaryParameters (MathConstants<float>::pi * 1.25f, MathConstants<float>::pi * 1.75f, true);

    // push buttons: lit lenses (CASHMERE IN's colour follows the state, see updateEnablement); Link is a plain
    // natural-anodized cap that stays pushed in while linked
    setupButton (autoGainBtn, kAnoSilver, kGreen,  "AUTO GAIN");
    setupButton (cashmereBtn,     kAnoSilver, kPurple, "CASHMERE IN");
    setupButton (linkBtn,     kAnoSilver, Colours::transparentBlack, "LINK");
    setupButton (zenerBtn,    kAnoSilver, kAmber,  "CRYSTAL DRIVE");
    buttonAtt.push_back (std::make_unique<BA> (proc.apvts, ParamIDs::autoGain, autoGainBtn));
    // CASHMERE IN steps through Off -> Red -> Blue -> Both; the Red On / Blue On parameters stay
    // (automation, state and the engine use them), the button only drives them
    cashmereBtn.setClickingTogglesState (false);
    cashmereBtn.setTooltip ("Cashmere In: Off > Red > Blue > Both (purple)");
    cashmereBtn.onClick = [this] { stepCashmere(); };
    buttonAtt.push_back (std::make_unique<BA> (proc.apvts, ParamIDs::link,     linkBtn));
    buttonAtt.push_back (std::make_unique<BA> (proc.apvts, ParamIDs::zener,    zenerBtn));

    // options, as plain caps like Link (pushed in = on)
    setupButton (matchBtn,  kAnoSilver, Colours::transparentBlack, "MATCH");
    setupButton (tolBtn,    kAnoSilver, Colours::transparentBlack, "TOLERANCE");
    setupButton (memBtn,    kAnoSilver, Colours::transparentBlack, "BIAS MEMORY");
    setupButton (depthBtn,  kAnoSilver, Colours::transparentBlack, "DEPTH");
    depthBtn.setTooltip ("Depth: Red keeps its colour in quiet passages and adds air to the highs (works while Red is on)");
    matchBtn.setTooltip ("Loudness Match: keeps the output as loud as the input (K-weighted, settles over a few seconds)");
    tolBtn.setTooltip ("Channel Tolerance: small fixed differences between left and right, like two real units");
    memBtn.setTooltip ("Bias Memory: loud bass holds back the 2nd harmonic, recovering over about a second");
    buttonAtt.push_back (std::make_unique<BA> (proc.apvts, ParamIDs::loudMatch,  matchBtn));
    buttonAtt.push_back (std::make_unique<BA> (proc.apvts, ParamIDs::tolerance,  tolBtn));
    buttonAtt.push_back (std::make_unique<BA> (proc.apvts, ParamIDs::biasMemory, memBtn));
    buttonAtt.push_back (std::make_unique<BA> (proc.apvts, ParamIDs::depth,      depthBtn));

    // Auto Gain: the Output knob follows the Input knob straight away (the processor's timer also
    // catches host changes)
    inputKnob.onValueChange = [this] { proc.followInputTrim(); };
    autoGainBtn.setTooltip ("Auto Gain: links the trims. Turning Input turns Output the other way; Output alone sets the level");

    // Link: either knob moves both (the processor also treats Red as the master while linked)
    redKnob.onValueChange  = [this] { syncLinked (redKnob, blueKnob); };
    blueKnob.onValueChange = [this] { syncLinked (blueKnob, redKnob); };
    linkBtn.onClick = [this] { syncLinked (redKnob, blueKnob); };

    addAndMakeVisible (monoBtn);
    buttonAtt.push_back (std::make_unique<BA> (proc.apvts, ParamIDs::mono, monoBtn));

    addAndMakeVisible (meter);
    addAndMakeVisible (inMeter);
    addAndMakeVisible (calLabel);
    addAndMakeVisible (drawer);   // last: above every control
    // Scalable: the panel is laid out at 1100 x 420 and drawn through a transform (60 % to 200 %);
    // the size is kept with the session, and new windows open at the last size used
    setResizable (true, true);
    setResizeLimits (roundToInt (kW * 0.6f), roundToInt (kH * 0.6f), kW * 2, kH * 2);
    getConstrainer()->setFixedAspectRatio ((double) kW / (double) kH);
    const float sc = jlimit (0.6f, 2.0f, proc.uiScale.load());
    setSize (roundToInt (kW * sc), roundToInt (kH * sc));
    updateEnablement();
    startTimerHz (30);
}

LustreAudioProcessorEditor::~LustreAudioProcessorEditor()
{
    stopTimer();
    if (resizeSettle > 0) --lnf.images->liveResizes;   // closed mid-resize
    if (--lnf.images->openEditors == 0) lnf.images->keepOnlyLatestScale();
    setLookAndFeel (nullptr);
}

void LustreAudioProcessorEditor::setupKnob (Slider& s, const char* id, Colour accent, int ticks, bool)
{
    s.setTitle (proc.apvts.getParameter (id)->getName (64));
    s.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
    s.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
    s.setPopupDisplayEnabled (true, true, this);
    s.setMouseDragSensitivity (220);
    s.setVelocityBasedMode (false);
    s.setRotaryParameters (MathConstants<float>::pi * 1.2f, MathConstants<float>::pi * 2.8f, true);
    s.getProperties().set ("accent", accent.toString());
    s.getProperties().set ("capImg", accent == kCapRed ? "red" : accent == kCapNavy ? "navy" : accent == kCapCream ? "cream" : "black");
    s.getProperties().set ("ticks", ticks);
    addAndMakeVisible (s);
    sliderAtt.push_back (std::make_unique<SA> (proc.apvts, id, s));
    s.setDoubleClickReturnValue (true, (double) proc.apvts.getParameterRange (id)
                                           .convertFrom0to1 (proc.apvts.getParameter (id)->getDefaultValue()));
}

void LustreAudioProcessorEditor::setupButton (ToggleButton& b, Colour anodize, Colour led, const String& legend)
{
    b.getProperties().set ("anodize", anodize.toString());
    b.getProperties().set ("led", led.toString());
    b.setButtonText (legend);
    b.setClickingTogglesState (true);
    addAndMakeVisible (b);
}

void LustreAudioProcessorEditor::syncLinked (Slider& from, Slider& to)
{
    if (syncing || ! linkBtn.getToggleState() || to.getValue() == from.getValue()) return;
    const ScopedValueSetter<bool> guard (syncing, true);
    to.setValue (from.getValue(), sendNotificationSync);
}

bool LustreAudioProcessorEditor::redOn() const  { return proc.apvts.getRawParameterValue (ParamIDs::redOn)->load() > 0.5f; }
bool LustreAudioProcessorEditor::blueOn() const { return proc.apvts.getRawParameterValue (ParamIDs::blueOn)->load() > 0.5f; }

void LustreAudioProcessorEditor::stepCashmere()
{
    const int state = (redOn() ? 1 : 0) | (blueOn() ? 2 : 0);      // 0 off, 1 red, 2 blue, 3 both
    static const int next[4] { 1, 2, 3, 0 };                        // off -> red, red -> blue, blue -> both, both -> off
    const int n = next[state];
    auto set = [this] (const char* id, bool on)
    {
        auto* p = proc.apvts.getParameter (id);
        p->beginChangeGesture();
        p->setValueNotifyingHost (on ? 1.0f : 0.0f);
        p->endChangeGesture();
    };
    set (ParamIDs::redOn, (n & 1) != 0);
    set (ParamIDs::blueOn, (n & 2) != 0);
    updateEnablement();
}

// CASHMERE IN shows the state (lens red / blue / purple, pushed in and lit when the Cashmere is on).
void LustreAudioProcessorEditor::updateEnablement()
{
    const bool r = redOn(), b = blueOn();
    const int state = (r ? 1 : 0) | (b ? 2 : 0);
    if (state == enableState) return;
    enableState = state;
    cashmereBtn.getProperties().set ("led", (r && b ? kPurple : (r ? kRed : (b ? kBlue : kPurple))).toString());
    cashmereBtn.setToggleState (r || b, dontSendNotification);
    cashmereBtn.repaint();   // only the CASHMERE IN light shows the state; the knobs keep their look
}

void LustreAudioProcessorEditor::timerCallback()
{
    if (resizeSettle > 0 && --resizeSettle == 0)   // the drag is over: redraw with images rescaled exactly
    {
        --lnf.images->liveResizes;
        repaint();
    }


    // output meter in dBu: 0 VU (+4 dBu) sits at the calibration level (neutral: 0 dBFS = +24 dBu)
    const float dbuAt0dBFS = 4.0f - proc.calibrationDb();
    auto toDbu = [&] (float peak) { return Decibels::gainToDecibels (peak, -120.0f) + dbuAt0dBFS; };
    meter.setLevels (toDbu (proc.outPeak[0].load()), toDbu (proc.outPeak[1].load()));

    // input meter: the highest peak since the last frame, and where the current settings start to saturate
    // (measured on the engine, which the calibration hits harder or softer than the meter shows)
    inMeter.setPeak (Decibels::gainToDecibels (proc.inPeakMax.exchange (0.0f), -120.0f));
    onset.request (proc.currentVoicing());
    if (onset.ready())
    {
        const float drive = proc.calibrationDriveDb();
        inMeter.setOnset (onset.begins() - drive, onset.driven() - drive);
    }

    bool dirty = false;
    for (int c = 0; c < 2; ++c)
    {
        const float d = redOn() || blueOn() ? proc.getDriveLed (c) : 0.0f;
        if (std::abs (d - driveLed[c]) > 0.02f) dirty = true;
        driveLed[c] = d;
    }
    if (dirty)   // just the LED (with its halo), not the knobs around it
        repaintPanel (Rectangle<int> (40, 40).withCentre ({ linkBtn.getBounds().getCentreX(), 176 }));
    updateEnablement();
}

// -----------------------------------------------------------------------------
void LustreAudioProcessorEditor::repaintPanel (Rectangle<int> r)
{
    repaint (r.toFloat().transformedBy (AffineTransform::scale (uiScale)).getSmallestIntegerContainer().expanded (1));
}

void LustreAudioProcessorEditor::resized()
{
    const float newScale = jlimit (0.3f, 4.0f, (float) getWidth() / (float) kW);
    if (std::abs (newScale - uiScale) > 1.0e-4f && isShowing())
    {
        if (resizeSettle == 0) ++lnf.images->liveResizes;
        resizeSettle = 8;   // frames (30 a second) after the last step
    }
    uiScale = newScale;
    proc.uiScale = uiScale;
    LustreAudioProcessor::lastUiScale() = uiScale;
    const auto panelTransform = AffineTransform::scale (uiScale);

    secInput   = { 46,  62, 160, 344 };
    secCashmere    = { 218, 62, 586, 344 };
    secOutput  = { 816, 62, 238, 344 };

    auto place = [] (Component& c, int cx, int cy, int size) { c.setBounds (cx - size / 2, cy - size / 2, size, size); };

    // input: level LEDs, trim, auto gain
    place (inputKnob, secInput.getCentreX(), 222, 124);
    place (autoGainBtn, secInput.getX() + 50, 334, 42);   // lit buttons: lens about 28 px (CASHMERE IN 31)
    place (matchBtn,    secInput.getRight() - 40, 334, 40);

    // cashmere: Blue | Drive + Link | Red, their In buttons
    // below them, Harmonics and Zener on the right
    constexpr int cxBlue = 300, cxMid = 405, cxRed = 510, cxRight = 704, cyKnob = 196, cyBtn = 330;
    place (blueKnob, cxBlue, cyKnob, 132);
    place (redKnob,  cxRed,  cyKnob, 132);
    place (linkBtn,  cxMid,  238, 40);   // plain anodized cap, about 25 px
    place (cashmereBtn,  cxMid,  cyBtn, 46);
    place (harmKnob, cxRight, cyKnob, 116);
    place (zenerBtn, cxRight, cyBtn, 42);
    place (tolBtn,   cxBlue, cyBtn, 40);
    place (memBtn,   cxRed,  cyBtn, 40);
    place (depthBtn, (cxRed + cxRight) / 2, cyBtn, 40);

    // output: meters, trim, blend
    meter.setBounds (secOutput.getX() + 16, 104, 74, 282);
    inMeter.setBounds (secInput.getX() + 8, 114, secInput.getWidth() - 16, 31);
    calLabel.setBounds (secInput.getX() + 6, 287, secInput.getWidth() - 12, 16);
    drawer.place (40, kW - 80, kH);
    place (outputKnob, secOutput.getRight() - 68, 182, 114);
    place (mixKnob,    secOutput.getRight() - 68, 330, 82);

    // every child is laid out in panel units and scaled with it (not the host's resize corner or the tooltips)
    for (auto* c : getChildren())
        if (dynamic_cast<ResizableCornerComponent*> (c) == nullptr && dynamic_cast<ResizableBorderComponent*> (c) == nullptr
            && dynamic_cast<TooltipWindow*> (c) == nullptr)
            c->setTransform (panelTransform);

    osKnob.setBounds (954, 13, 36, 36);
    monoBtn.setBounds (650, 8, 96, 44);   // written in the header, between the subtitle and Oversampling

    // ---- matte black painted steel, rendered once (only without the rendered faceplate) ----
    if (lnf.images->has ("faceplate")) { panelTexture = {}; return; }
    panelTexture = Image (Image::ARGB, kW, kH, true);
    Graphics g (panelTexture);
    Random rng (1971);
    g.setGradientFill (ColourGradient (Colour (0xff1e1e20), 0, 0, Colour (0xff111112), 0, (float) kH, false));   // ears
    g.fillAll();
    auto face = Rectangle<int> (34, 0, kW - 68, kH);
    g.setGradientFill (ColourGradient (Colour (0xff1b1b1d), 0, 0, Colour (0xff0e0e0f), 0, (float) kH, false));
    g.fillRect (face);
    for (int i = 0; i < 26000; ++i)   // fine paint texture
    {
        const int xx = face.getX() + rng.nextInt (face.getWidth()), yy = rng.nextInt (kH);
        g.setColour ((rng.nextBool() ? Colours::white : Colours::black).withAlpha (rng.nextFloat() * 0.05f));
        g.fillRect (xx, yy, 1, 1);
    }
    g.setColour (Colours::black);
    g.drawVerticalLine (face.getX(), 0, (float) kH);
    g.drawVerticalLine (face.getRight() - 1, 0, (float) kH);
    g.setColour (Colours::white.withAlpha (0.07f));
    g.drawVerticalLine (face.getX() + 1, 0, (float) kH);
    g.drawHorizontalLine (0, (float) face.getX(), (float) face.getRight());
}

void LustreAudioProcessorEditor::paint (Graphics& g)
{
    g.addTransform (AffineTransform::scale (uiScale));   // the panel is drawn in its 1100 x 420 units
    if (lnf.images->draw (g, "faceplate", Rectangle<float> (0, 0, (float) kW, (float) kH)))   // rendered panel (ears, slots and screws included)
    {
    }
    else
    {
    g.drawImageAt (panelTexture, 0, 0);

    // rack-ear slots and screws
    for (int side = 0; side < 2; ++side)
    {
        const float x = side == 0 ? 17.0f : (float) kW - 17.0f;
        for (float yy : { 52.0f, (float) kH - 52.0f })
        {
            auto slot = Rectangle<float> (14.0f, 26.0f).withCentre ({ x, yy });
            g.setColour (Colour (0xff050505));
            g.fillRoundedRectangle (slot, 7.0f);
            g.setColour (Colours::white.withAlpha (0.10f));
            g.drawRoundedRectangle (slot.translated (0, 1), 7.0f, 0.8f);
            drawScrew (g, { x, yy + 3.0f }, 6.5f, side == 0 ? 0.3f : 1.1f);
        }
    }
    }

    // header
    engrave (g, "LUSTRE", { 60, 12, 160, 32 }, 25.0f, Justification::centredLeft);
    engrave (g, "TX", { 176, 14, 40, 30 }, 18.0f, Justification::centredLeft, kRed.brighter (0.15f));
    engrave (g, "MASTERING SATURATION", { 230, 16, 210, 26 }, 11.0f, Justification::centredLeft, kLegendDim);
   #if LUSTRE_PRODUCTION_IDENTITY
    constexpr auto versionText = "v" LUSTRE_VERSION;
   #else
    constexpr auto versionText = "v" LUSTRE_VERSION " DEV";
   #endif
    engrave (g, versionText, { 437, 16, 90, 26 }, 11.0f, Justification::centredLeft, kLegendDim);
    engrave (g, "OVERSAMPLING", { 790, 16, 120, 26 }, 10.0f, Justification::centredRight, kLegendDim);
    {
        const auto c = osKnob.getBounds().toFloat().getCentre();
        const char* labs[3] { "2x", "4x", "8x" };
        for (int i = 0; i < 3; ++i)
        {
            const float a = MathConstants<float>::pi * (1.25f + 0.5f * (float) i / 2.0f);
            auto p = c.getPointOnCircumference (25.0f, a);
            engrave (g, labs[i], Rectangle<float> (24, 12).withCentre (p.translated (i == 0 ? -9.0f : (i == 2 ? 9.0f : 0.0f), i == 1 ? -3.0f : 0.0f)), 9.0f,
                     Justification::centred, kLegendDim);
        }
    }

    // section frames: a thin white rounded outline with the title inside
    auto frame = [&] (Rectangle<int> r, const String& title)
    {
        auto rf = r.toFloat();
        g.setColour (kLegend.withAlpha (0.92f));
        g.drawRoundedRectangle (rf, 11.0f, 1.8f);
        engrave (g, title, rf.withHeight (30).translated (0, 6), 16.0f);
    };
    frame (secInput, "INPUT");
    frame (secCashmere, "SUPER DUPER CASHMERE");
    frame (secOutput, "OUTPUT");

    auto label = [&] (Component& c, const String& t, bool above, float size = 12.0f, float dy = 0.0f)
    {
        auto b = c.getBounds().toFloat();
        const float y = above ? b.getY() - 15.0f + dy : b.getBottom() - 4.0f + dy;
        engrave (g, t, { b.getX() - 40, y, b.getWidth() + 80, 16 }, size);
    };
    auto minMax = [&] (Component& c, const String& lo, const String& hi)
    {
        auto b = c.getBounds().toFloat();
        engrave (g, lo, { b.getX() - 18, b.getBottom() - 15, 40, 12 }, 9.0f, Justification::centred, kLegend);
        engrave (g, hi, { b.getRight() - 22, b.getBottom() - 15, 40, 12 }, 9.0f, Justification::centred, kLegend);
    };
    auto lamp = [&] (juce::Point<float> c, Colour col, float v, float size)
    {
        if (lnf.drawLed (g, col, c, size, v)) return;   // rendered LED, faded in by brightness
        auto led = Rectangle<float> (size, size).withCentre (c);
        if (v > 0.01f)   // soft glow on the paint around it
        {
            const float gr = size * 1.6f;
            ColourGradient glow (col.withAlpha (0.55f * v), c.x, c.y, col.withAlpha (0.0f), c.x + gr, c.y, true);
            g.setGradientFill (glow);
            g.fillEllipse (Rectangle<float> (gr * 2, gr * 2).withCentre (c));
        }
        g.setColour (Colour (0xff050505));
        g.fillEllipse (led.expanded (2.0f));
        g.setColour (col.darker (3.2f).interpolatedWith (col.brighter (0.45f), v));
        g.fillEllipse (led);
        g.setColour (Colours::white.withAlpha (0.18f));
        g.fillEllipse (led.reduced (size * 0.28f).translated (-size * 0.12f, -size * 0.14f));
    };

    // input
    engrave (g, "INPUT LEVEL", { (float) secInput.getX(), 100, (float) secInput.getWidth(), 14 }, 11.0f);
    label (inputKnob, "TRIM", true);
    minMax (inputKnob, "-12", "+24");
    label (autoGainBtn, "AUTO GAIN", false, 11.0f);
    label (matchBtn, "MATCH", false, 11.0f, -2.0f);

    // cashmere
    label (blueKnob, "BLUE", true);
    label (redKnob, "RED", true);
    label (harmKnob, "DRIVE", true);   // Harmonics on the Cashmere + the Zener's intensity (ID "harmonics")
    minMax (blueKnob, "MIN", "MAX");
    minMax (redKnob, "MIN", "MAX");
    minMax (harmKnob, "MIN", "MAX");
    {
        const float cx = (float) linkBtn.getBounds().getCentreX();
        engrave (g, "DRIVE", { cx - 40, 148, 80, 14 }, 11.0f);
        lamp ({ cx, 176.0f }, kRed, jmax (driveLed[0], driveLed[1]), 10.5f);
    }
    label (linkBtn, "LINK", false, 11.0f, -2.0f);
    label (cashmereBtn, "CASHMERE IN", false, 11.0f);
    label (zenerBtn, "CRYSTAL DRIVE", false, 11.0f);
    label (tolBtn, "TOLERANCE", false, 11.0f, -2.0f);
    label (memBtn, "BIAS MEMORY", false, 11.0f, -2.0f);
    label (depthBtn, "DEPTH", false, 11.0f, -2.0f);

    // output
    engrave (g, "dBu", { (float) meter.getX(), (float) meter.getBottom() + 1, (float) meter.getWidth(), 12 }, 9.0f,
             Justification::centred, kLegendDim);
    label (outputKnob, "TRIM", true);
    minMax (outputKnob, "-24", "+12");
    label (mixKnob, "BLEND", true);
    minMax (mixKnob, "DRY", "WET");
}

void LustreAudioProcessorEditor::paintOverChildren (Graphics& g)
{
    g.addTransform (AffineTransform::scale (uiScale));
    if (! lnf.images->has ("faceplate")) drawVignette (g);   // otherwise it's baked into the cached panel
}
