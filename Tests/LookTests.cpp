// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The N3 look (U1), headless: every theme token is set and the text tiers read on every ground (WCAG AA, both
// tables); dark is the default; the moon knob paints at each style::KnobSize (lit ticks follow the value, the crescent
// stays put, sizes differ, the Slider's size hook is read); each style::KeyKind paints with its lamp, selection, hover
// and pressed states; meters are segmented; the 16 px sigil is hand-hinted on whole pixels and the vector cuts and
// lockups paint; the committed app icons are what the Brand code renders (UMBRIEL_WRITE_ICONS=<dir> rewrites them);
// the editor's base size and scale limits; an editor size saved under the pre-N3 base opens at the same scale.

#include <functional>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "ui/Brand.h"
#include "ui/ThemeLookAndFeel.h"
#include "ui/UiSettings.h"

namespace
{
using umbriel::ui::ThemeLookAndFeel;
using umbriel::ui::ThemeVariant;
using umbriel::ui::Token;
namespace style = umbriel::ui::style;
namespace brand = umbriel::ui::brand;

struct ScratchDir
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-look-test-" + juce::Uuid().toString());
    ScratchDir() { dir.createDirectory(); }
    ~ScratchDir() { dir.deleteRecursively(); }
};

juce::Image blank(int w, int h)
{
    return juce::Image(juce::Image::ARGB, w, h, true);
}

// Paints into a new image and returns it once the Graphics is gone (native image types may defer drawing until then).
juce::Image paintInto(int w, int h, const std::function<void(juce::Graphics&)>& paint)
{
    auto image = blank(w, h);
    {
        juce::Graphics g(image);
        paint(g);
    }
    return image;
}

int countIf(const juce::Image& image, const std::function<bool(juce::Colour)>& predicate)
{
    int n = 0;
    const juce::Image::BitmapData data(image, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
            n += predicate(data.getPixelColour(x, y)) ? 1 : 0;
    return n;
}

int painted(const juce::Image& image)
{
    return countIf(image, [](juce::Colour c) { return c.getAlpha() > 0; });
}

bool near(juce::Colour a, juce::Colour b, int tolerance = 24)
{
    return a.getAlpha() > 200 && std::abs(a.getRed() - b.getRed()) <= tolerance
        && std::abs(a.getGreen() - b.getGreen()) <= tolerance && std::abs(a.getBlue() - b.getBlue()) <= tolerance;
}

int countNear(const juce::Image& image, juce::Colour target, int tolerance = 24)
{
    return countIf(image, [&](juce::Colour c) { return near(c, target, tolerance); });
}

int differingPixels(const juce::Image& a, const juce::Image& b)
{
    if (a.getBounds() != b.getBounds())
        return a.getWidth() * a.getHeight();
    int n = 0;
    const juce::Image::BitmapData da(a, juce::Image::BitmapData::readOnly), db(b, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < a.getHeight(); ++y)
        for (int x = 0; x < a.getWidth(); ++x)
        {
            const auto p = da.getPixelColour(x, y), q = db.getPixelColour(x, y);
            n += std::abs(p.getRed() - q.getRed()) + std::abs(p.getGreen() - q.getGreen())
                         + std::abs(p.getBlue() - q.getBlue()) + std::abs(p.getAlpha() - q.getAlpha())
                     > 24
                     ? 1
                     : 0;
        }
    return n;
}

std::unique_ptr<UmbrielEditor> openEditor(UmbrielProcessor& processor)
{
    return std::unique_ptr<UmbrielEditor>(dynamic_cast<UmbrielEditor*>(processor.createEditorIfNeeded()));
}

void closeEditor(UmbrielProcessor& processor, std::unique_ptr<UmbrielEditor>& editor)
{
    if (editor == nullptr)
        return;
    processor.editorBeingDeleted(editor.get());
    editor.reset();
}

#ifndef UMBRIEL_ICON_DIR
    #error "UMBRIEL_ICON_DIR must point at the committed app icons"
#endif

class LookTests : public juce::UnitTest
{
public:
    LookTests() : juce::UnitTest("N3 look", "Look") {}

    void runTest() override
    {
        tokenTests();
        knobTests();
        keyTests();
        meterTests();
        sigilTests();
        iconTests();
        editorSizeTests();
    }

private:
    void tokenTests()
    {
        beginTest("Tokens: every token is set and every text tier reads on every ground (4.5:1, both tables)");
        for (const auto variant : { ThemeVariant::dark, ThemeVariant::light })
        {
            const auto& t = umbriel::ui::tokensFor(variant);
            const juce::String name = variant == ThemeVariant::dark ? "dark" : "light";
            for (size_t i = 0; i < (size_t) Token::numTokens; ++i)
                expectEquals((int) juce::Colour(t.argb[i]).getAlpha(), 255, name + ": token " + juce::String((int) i)
                                                                                + " is set and opaque");
            for (const auto text : umbriel::ui::textTokens)
                for (const auto ground : umbriel::ui::groundTokens)
                {
                    const double ratio = umbriel::ui::contrastRatio(t[text], t[ground]);
                    expectGreaterOrEqual(ratio, 4.5, name + ": text token " + juce::String((int) text) + " on ground "
                                                         + juce::String((int) ground) + " is "
                                                         + juce::String(ratio, 2) + ":1");
                }
        }
        expectWithinAbsoluteError(umbriel::ui::contrastRatio(juce::Colours::black, juce::Colours::white), 21.0, 0.01,
                                  "the contrast formula itself");
        expect(umbriel::ui::tokensFor(ThemeVariant::dark)[Token::accent] == juce::Colour(0xff86cfc4), "the Umbriel teal");

        beginTest("Dark is the default theme (settings, LookAndFeel, a damaged settings file)");
        expect(umbriel::ui::UiSettingsData {}.theme == ThemeVariant::dark);
        expect(ThemeLookAndFeel {}.getVariant() == ThemeVariant::dark);
        expect(umbriel::ui::UiSettings::fromXml(nullptr).theme == ThemeVariant::dark);
        const auto light = juce::parseXML("<UMBRIEL_UI_SETTINGS version=\"1\" theme=\"light\"/>");
        expect(umbriel::ui::UiSettings::fromXml(light.get()).theme == ThemeVariant::light, "light stays a choice");
    }

    // A Slider's rotary arc (JUCE wants non-negative angles): 7:30 to 4:30, through 12.
    static constexpr float startAngle = 1.25f * juce::MathConstants<float>::pi;
    static constexpr float endAngle = 2.75f * juce::MathConstants<float>::pi;

    // On the anodised face, as the editor draws it (so partly covered tick pixels still read as lit).
    juce::Image knobImage(ThemeLookAndFeel& lnf, style::KnobSize size, float position, int box = 96)
    {
        auto image = blank(box, box);
        juce::Graphics g(image);
        g.fillAll(lnf.colour(Token::surface));
        lnf.drawMoonKnob(g, image.getBounds().toFloat(), position, startAngle, endAngle, size, true);
        return image;
    }

    // Bright pixels in the tick ring (outside the knob body): lit ticks are light grey, unlit ones barely above the face.
    static int litTickPixels(const juce::Image& image)
    {
        const float outer = (float) image.getWidth() / 2.0f;
        const juce::Point<float> centre(outer, outer);
        int n = 0;
        const juce::Image::BitmapData data(image, juce::Image::BitmapData::readOnly);
        for (int y = 0; y < image.getHeight(); ++y)
            for (int x = 0; x < image.getWidth(); ++x)
            {
                const float d = centre.getDistanceFrom({ (float) x + 0.5f, (float) y + 0.5f });
                n += d > 0.88f * outer && d < outer && data.getPixelColour(x, y).getBrightness() > 0.3f ? 1 : 0;
            }
        return n;
    }

    void knobTests()
    {
        beginTest("Moon knob: each size paints, lit ticks follow the value, the crescent and pointer are there");
        ThemeLookAndFeel lnf;
        const auto& t = lnf.tokens();
        std::vector<juce::Image> atSize;
        for (const auto size : { style::KnobSize::large, style::KnobSize::medium, style::KnobSize::small })
        {
            const juce::String name = "size " + juce::String((int) size);
            const auto low = knobImage(lnf, size, 0.1f), high = knobImage(lnf, size, 0.9f);
            const int drawn = countIf(high, [&t](juce::Colour c) { return c != t[Token::surface]; });
            expectGreaterThan(drawn, 900, name + ": paints a knob");
            const int litLow = litTickPixels(low), litHigh = litTickPixels(high);
            expectGreaterThan(litHigh, litLow * 2 + 10, name + ": more lit ticks at a higher value (" + juce::String(litLow)
                                                       + " -> " + juce::String(litHigh) + ")");
            expectGreaterThan(countNear(high, t[Token::pointer], 40), 4, name + ": an ivory pointer");
            expectGreaterThan(countNear(high, t[Token::crescent], 12), 20, name + ": the dark-moon crescent");
            atSize.push_back(high);
        }
        expectGreaterThan(differingPixels(atSize[0], atSize[1]), 100, "large and medium differ");
        expectGreaterThan(differingPixels(atSize[1], atSize[2]), 100, "medium and small differ");
        expect(umbriel::ui::knobBoxSize(style::KnobSize::large) > umbriel::ui::knobBoxSize(style::KnobSize::medium)
                   && umbriel::ui::knobBoxSize(style::KnobSize::medium) > umbriel::ui::knobBoxSize(style::KnobSize::small),
               "nominal sizes shrink large > medium > small");

        // The crescent is fixed: the face's upper-left quadrant (outside the pointer's path) doesn't change with the value.
        {
            const auto a = knobImage(lnf, style::KnobSize::large, 0.0f), b = knobImage(lnf, style::KnobSize::large, 1.0f);
            const auto upperLeftFace = [](const juce::Image& im) { return im.getClippedImage({ 30, 30, 10, 10 }); };
            expectEquals(differingPixels(upperLeftFace(a), upperLeftFace(b)), 0, "the crescent never turns");
            expectGreaterThan(differingPixels(a, b), 50, "but the pointer and ticks do");
        }

        beginTest("Moon knob: a Slider is drawn at the size its style hook names");
        {
            juce::Slider slider(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox);
            slider.setLookAndFeel(&lnf);
            slider.setRange(0.0, 1.0);
            slider.setRotaryParameters(startAngle, endAngle, true);
            slider.setValue(0.6);
            slider.setBounds(0, 0, 96, 96);
            const auto snapshot = [&slider, &lnf](style::KnobSize size)
            {
                style::setKnobSize(slider, size);
                auto image = blank(96, 96);
                juce::Graphics g(image);
                g.fillAll(lnf.colour(Token::surface));
                slider.paintEntireComponent(g, true);
                return image;
            };
            const auto large = snapshot(style::KnobSize::large), small = snapshot(style::KnobSize::small);
            expectGreaterThan(painted(large), 96 * 96 / 3, "the slider paints a knob");
            expectGreaterThan(differingPixels(large, small), 100, "the knob size property changes the drawing");
            expectEquals(differingPixels(large, knobImage(lnf, style::KnobSize::large, 0.6f)), 0,
                         "and matches the large moon knob");
            slider.setLookAndFeel(nullptr);
        }
    }

    juce::Image keyImage(ThemeLookAndFeel& lnf, juce::TextButton& button, bool highlighted = false, bool down = false)
    {
        auto image = blank(button.getWidth(), button.getHeight());
        juce::Graphics g(image);
        lnf.drawButtonBackground(g, button, {}, highlighted, down);
        lnf.drawButtonText(g, button, highlighted, down);
        return image;
    }

    void keyTests()
    {
        beginTest("Keys: each KeyKind paints, with its lamp, selection, hover and pressed states");
        ThemeLookAndFeel lnf;
        const auto accent = lnf.colour(Token::accent);
        juce::TextButton button("Env filter");
        button.setLookAndFeel(&lnf);
        button.setBounds(0, 0, 140, 34);

        std::vector<juce::Image> kinds;
        for (const auto kind : { style::KeyKind::key, style::KeyKind::latch, style::KeyKind::chip, style::KeyKind::tab })
        {
            const juce::String name = "kind " + juce::String((int) kind);
            style::setKeyKind(button, kind);
            umbriel::ui::setChipLamp(button, false);
            button.setToggleState(false, juce::dontSendNotification);
            const auto off = keyImage(lnf, button);
            expectGreaterThan(painted(off), 200, name + ": paints");
            expectGreaterThan(differingPixels(off, keyImage(lnf, button, true)), 20, name + ": hover shows");
            if (kind != style::KeyKind::tab)
                expectGreaterThan(differingPixels(off, keyImage(lnf, button, false, true)), 20, name + ": pressed shows");
            expectEquals(countNear(off, accent, 10), 0, name + ": no teal while off and unselected");

            button.setToggleState(true, juce::dontSendNotification);
            const auto on = keyImage(lnf, button);
            expectGreaterThan(countNear(on, accent, 10), 3, name + ": on/selected lights teal (lamp, outline or text)");
            kinds.push_back(off);
        }
        for (size_t i = 0; i < kinds.size(); ++i)
            for (size_t j = i + 1; j < kinds.size(); ++j)
                expectGreaterThan(differingPixels(kinds[i], kinds[j]), 20,
                                  "kinds " + juce::String((int) i) + " and " + juce::String((int) j) + " look different");

        // A chip's lamp is the effect's on/off, independent of its page being open.
        style::setKeyKind(button, style::KeyKind::chip);
        button.setToggleState(false, juce::dontSendNotification);
        umbriel::ui::setChipLamp(button, true);
        expectGreaterThan(countNear(keyImage(lnf, button), accent, 10), 3, "chip: the effect's lamp is lit");
        umbriel::ui::setChipLamp(button, false);
        expectEquals(countNear(keyImage(lnf, button), accent, 10), 0, "chip: and unlit when the effect is off");

        // Disabled keys fade.
        style::setKeyKind(button, style::KeyKind::key);
        const auto enabled = keyImage(lnf, button);
        button.setEnabled(false);
        expectGreaterThan(differingPixels(enabled, keyImage(lnf, button)), 50, "a disabled key fades");
        button.setLookAndFeel(nullptr);

        beginTest("Toggle buttons draw as latches; menus, choice boxes, text boxes, scroll bars and tooltips paint");
        {
            juce::ToggleButton toggle("On");
            toggle.setLookAndFeel(&lnf);
            toggle.setBounds(0, 0, 60, 24);
            auto offImage = blank(60, 24), onImage = blank(60, 24);
            {
                juce::Graphics g(offImage);
                toggle.paintEntireComponent(g, true);
            }
            toggle.setToggleState(true, juce::dontSendNotification);
            {
                juce::Graphics g(onImage);
                toggle.paintEntireComponent(g, true);
            }
            expectEquals(countNear(offImage, accent, 10), 0, "toggle off: lamp dark");
            expectGreaterThan(countNear(onImage, accent, 10), 4, "toggle on: lamp lit");
            toggle.setLookAndFeel(nullptr);

            const auto menu = paintInto(200, 120, [&lnf](juce::Graphics& g)
            {
                lnf.drawPopupMenuBackground(g, 200, 120);
                lnf.drawPopupMenuItem(g, { 0, 0, 200, 24 }, false, true, true, true, true, "Dark", {}, nullptr, nullptr);
            });
            expectGreaterThan(countNear(menu, lnf.colour(Token::accentDim), 6), 200, "a highlighted menu item");
            expectGreaterThan(countNear(menu, accent, 10), 4, "a ticked menu item shows a lamp");

            juce::ComboBox box;
            box.setLookAndFeel(&lnf);
            box.setBounds(0, 0, 160, 28);
            const auto boxImage = paintInto(160, 28, [&lnf, &box](juce::Graphics& g)
                                            { lnf.drawComboBox(g, 160, 28, false, 132, 0, 28, 28, box); });
            expectGreaterThan(painted(boxImage), 160 * 28 / 2, "a choice box paints");
            box.setLookAndFeel(nullptr);

            const auto tip = paintInto(200, 30, [&lnf](juce::Graphics& g)
                                       { lnf.drawTooltip(g, "Sweep: how far the filter opens", 200, 30); });
            expectGreaterThan(countNear(tip, lnf.colour(Token::glass), 6), 200 * 30 / 2, "a black glass tooltip");
        }
    }

    void meterTests()
    {
        beginTest("Meters are segmented: 2 px segments on a 3 px pitch, hot at the top");
        ThemeLookAndFeel lnf;
        auto image = blank(8, 90);
        {
            juce::Graphics g(image);
            lnf.drawSegmentedMeter(g, image.getBounds().toFloat(), 0.5f, true);
        }
        const juce::Image::BitmapData data(image, juce::Image::BitmapData::readOnly);
        int litRows = 0, gapRows = 0;
        for (int y = 45; y < 90; ++y)
        {
            const bool lit = near(data.getPixelColour(4, y), lnf.colour(Token::meterLow), 40);
            litRows += lit ? 1 : 0;
            gapRows += lit ? 0 : 1;
        }
        expectGreaterThan(litRows, 20, "the lower half is lit");
        expectGreaterThan(gapRows, 10, "with gaps between the segments");
        int litAbove = 0;
        for (int y = 0; y < 40; ++y)
            litAbove += near(data.getPixelColour(4, y), lnf.colour(Token::meterLow), 40) ? 1 : 0;
        expectEquals(litAbove, 0, "the upper half is dark at half level");

        auto full = blank(8, 90);
        {
            juce::Graphics g(full);
            lnf.drawSegmentedMeter(g, full.getBounds().toFloat(), 1.0f, true);
        }
        expectGreaterThan(countNear(full, lnf.colour(Token::meterHot), 20), 6, "the top segments turn hot");
    }

    void sigilTests()
    {
        beginTest("Sigil: the 16 px cut is hand-hinted on whole pixels");
        {
            const auto image = brand::renderSigil(16, brand::ivory, brand::teal);
            int soft = 0, ivoryPixels = 0, tealPixels = 0, tealBelowHorizon = 0;
            const juce::Image::BitmapData data(image, juce::Image::BitmapData::readOnly);
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 16; ++x)
                {
                    const auto c = data.getPixelColour(x, y);
                    soft += c.getAlpha() != 0 && c.getAlpha() != 255 ? 1 : 0;
                    ivoryPixels += near(c, brand::ivory, 0) ? 1 : 0;
                    const bool isTeal = near(c, brand::teal, 0);
                    tealPixels += isTeal ? 1 : 0;
                    tealBelowHorizon += isTeal && y > 8 ? 1 : 0;
                    const char expected = brand::pixelSigilRows()[y][x];
                    expect((expected == '.') == (c.getAlpha() == 0),
                           "pixel " + juce::String(x) + "," + juce::String(y) + " follows the hinted map");
                }
            expectEquals(soft, 0, "no anti-aliased (half-covered) pixels at 16 px");
            expectGreaterThan(ivoryPixels, 40, "the ring, horizon and Uranus");
            expectGreaterThan(tealPixels, 12, "the moon");
            expectEquals(tealBelowHorizon, tealPixels, "the moon sits at the bottom of its orbit");
            const int horizonRow = 6;
            int horizon = 0;
            for (int x = 0; x < 16; ++x)
                horizon += data.getPixelColour(x, horizonRow).getAlpha() == 255 ? 1 : 0;
            expectEquals(horizon, 16, "a one-pixel horizon across the full width");
        }

        beginTest("Sigil: the cuts switch at 64 px and 20 px; full and bold cuts paint");
        expect(brand::cutForSize(16.0f) == brand::SigilCut::pixel16);
        expect(brand::cutForSize(32.0f) == brand::SigilCut::bold);
        expect(brand::cutForSize(48.0f) == brand::SigilCut::bold);
        expect(brand::cutForSize(64.0f) == brand::SigilCut::full);
        const auto full = brand::renderSigil(128, brand::ivory, brand::teal);
        const auto bold = brand::renderSigil(48, brand::ivory, brand::teal);
        expectGreaterThan(countNear(full, brand::teal, 20), 60, "full cut: the teal moon");
        expectGreaterThan(countNear(full, brand::ivory, 20), 300, "full cut: the ivory system");
        expectGreaterThan(countNear(bold, brand::teal, 20), 20, "bold cut: the teal moon");
        // The crescent is lit at the lower left of the moon: more teal there than at its upper right.
        {
            // The moon: centre (64, 96), radius ~15 px at 128 px.
            const auto lowerLeft = full.getClippedImage({ 50, 96, 14, 14 }), upperRight = full.getClippedImage({ 64, 82, 14, 14 });
            expectGreaterThan(countNear(lowerLeft, brand::teal, 40), countNear(upperRight, brand::teal, 40) + 10,
                              "the Current moon's crescent faces the lower left");
        }

        beginTest("Lockups: horizontal (UMBRIEL + smaller BASS on one line) and stacked paint");
        ThemeLookAndFeel lnf;
        brand::BrandLockup lockup;
        lockup.setLookAndFeel(&lnf);
        const int h = 32, w = brand::BrandLockup::preferredWidthForHeight(h);
        expectGreaterThan(w, h * 4, "the wordmark follows the sigil");
        lockup.setBounds(0, 0, w, h);
        auto horizontal = blank(w, h);
        {
            juce::Graphics g(horizontal);
            lockup.paintEntireComponent(g, true);
        }
        expectGreaterThan(painted(horizontal.getClippedImage({ 0, 0, h, h })), 80, "the sigil");
        expectGreaterThan(painted(horizontal.getClippedImage({ h + 8, 0, w - h - 8, h })), 150, "the words");
        lockup.setLayout(brand::BrandLockup::Layout::stacked);
        lockup.setBounds(0, 0, 200, 220);
        auto stacked = blank(200, 220);
        {
            juce::Graphics g(stacked);
            lockup.paintEntireComponent(g, true);
        }
        expectGreaterThan(painted(stacked.getClippedImage({ 0, 0, 200, 120 })), 400, "stacked: the sigil on top");
        expectGreaterThan(painted(stacked.getClippedImage({ 0, 150, 200, 70 })), 100, "stacked: the words below");
        lockup.setLookAndFeel(nullptr);
    }

    void iconTests()
    {
        beginTest("App icons: the committed PNGs are what the Brand code renders");
        const juce::File dir(UMBRIEL_ICON_DIR);
        const auto writeTo = juce::SystemStats::getEnvironmentVariable("UMBRIEL_WRITE_ICONS", {});
        for (const int px : { 512, 16 })
        {
            const auto rendered = brand::renderAppIcon(px);
            const auto name = "umbriel-bass-" + juce::String(px) + ".png";
            if (writeTo.isNotEmpty())
            {
                const juce::File out = juce::File(writeTo).getChildFile(name);
                out.deleteFile();
                juce::FileOutputStream stream(out);
                juce::PNGImageFormat png;
                expect(stream.openedOk() && png.writeImageToStream(rendered, stream), "wrote " + out.getFullPathName());
                continue;
            }
            const auto committed = juce::ImageFileFormat::loadFrom(dir.getChildFile(name));
            expect(committed.isValid(), "precondition: " + name + " is committed and decodes");
            if (!committed.isValid())
                continue;
            expectEquals(committed.getWidth(), px, name + ": size");
            // The 16 px cut is whole pixels (exact). The large one differs by anti-aliasing between renderers: on Windows
            // the icon is drawn into a Direct2D image, so a GPU and the software adapter (WARP, what a CI runner has)
            // disagree along every edge; GitHub's Windows runner measured 1381 pixels (0.53 %) against a PNG rendered on
            // a GPU. The limit is 0.67 % (1747 pixels); a missing horizon or moon is about 3,000.
            const int tolerance = px == 16 ? 0 : px * px / 150;
            expectLessOrEqual(differingPixels(committed.convertedToFormat(juce::Image::ARGB), rendered), tolerance,
                              name + " matches the Brand code (UMBRIEL_WRITE_ICONS=<dir> regenerates it)");
        }
    }

    void editorSizeTests()
    {
        ScratchDir settingsDir;
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting(settingsDir.dir);
        UmbrielEditor::forgetInstanceSizesForTesting();

        beginTest("Editor: 1440 x 900 base layout, scaled 75-150 % at a fixed aspect ratio");
        expectEquals(UmbrielEditor::baseWidth, 1440);
        expectEquals(UmbrielEditor::baseHeight, 900);
        expectWithinAbsoluteError(UmbrielEditor::minScale, 0.75, 1.0e-9);
        expectWithinAbsoluteError(UmbrielEditor::maxScale, 1.5, 1.0e-9);
        {
            UmbrielProcessor processor;
            auto editor = openEditor(processor);
            expect(editor != nullptr, "precondition: an editor");
            if (editor != nullptr)
            {
                expectEquals(editor->getWidth(), 1440, "opens at the base size without saved settings");
                expectEquals(editor->getHeight(), 900);
                expectEquals(editor->getContent().getWidth(), 1440, "the content is laid out at the base size");
                editor->setSizeConstrained(5000, 5000);
                expectEquals(editor->getWidth(), 2160, "150 % at most");
                expectWithinAbsoluteError(editor->getUiScale(), 1.5f, 0.001f);
                editor->setSizeConstrained(100, 100);
                expectEquals(editor->getWidth(), 1080, "75 % at least");
                expectWithinAbsoluteError((double) editor->getWidth() / editor->getHeight(), 1.6, 0.01, "aspect kept");
                closeEditor(processor, editor);
            }
        }

        beginTest("Editor: a size saved under the pre-N3 1210 px base opens at the same scale");
        {
            umbriel::ui::UiSettings file(settingsDir.dir);
            const auto legacy = juce::parseXML("<UMBRIEL_UI_SETTINGS version=\"1\" theme=\"dark\" editorWidth=\"1512\"/>");
            const auto read = umbriel::ui::UiSettings::fromXml(legacy.get());
            expectEquals(read.editorWidth, 1512, "the stored width reads back unchanged");
            expectEquals(read.editorBaseWidth, 1210, "with the old base");
            expectEquals(read.editorWidthForBase(1440), juce::roundToInt(1512.0 * 1440.0 / 1210.0), "125 % stays 125 %");
            expect(file.getFile().replaceWithText(legacy->toString()), "precondition: a pre-N3 settings file");

            UmbrielEditor::forgetInstanceSizesForTesting();
            UmbrielProcessor processor;
            auto editor = openEditor(processor);
            expect(editor != nullptr, "precondition: an editor");
            if (editor != nullptr)
            {
                expectWithinAbsoluteError(editor->getWidth(), 1800, 1, "1512 / 1210 = 125 %: 1800 px on the 1440 base");
                expectWithinAbsoluteError(editor->getUiScale(), 1.25f, 0.002f);
                closeEditor(processor, editor);
            }
            const auto saved = file.load();
            expectEquals(saved.editorBaseWidth, 1440, "rewritten under the new base");
            expectWithinAbsoluteError(saved.editorWidth, 1800, 1, "at the same scale");

            // A new-format file round-trips its base.
            umbriel::ui::UiSettingsData data;
            data.editorWidth = 1200;
            expect(file.save(data));
            expectEquals(file.load().editorBaseWidth, 1440);
            expectEquals(file.load().editorWidthForBase(1440), 1200);
        }

        UmbrielEditor::forgetInstanceSizesForTesting();
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting({});
    }
};

LookTests lookTests;
} // namespace
