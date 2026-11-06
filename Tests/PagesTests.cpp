// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The N3 station pages (lane U3): every registry parameter's home, page by page (N3-coverage §5), the MORE folds and
// their dot, the EQ curve's gestures, the Env filter's live graph, the hold-to-listen Phone preview, the slot cards'
// states and the pages' UI timers.

#include <complex>
#include <map>
#include <set>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "dsp/EnvelopeFilter.h"
#include "dsp/Filters.h"
#include "ui/pages/Pages.h"

namespace
{
using umbriel::ui::BoundControl;
using umbriel::ui::Station;
using umbriel::ui::StationPage;
using umbriel::ui::UiModel;
using Slot = UmbrielProcessor::Slot;
namespace pid = umbriel::params;

const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
const juce::File stateFixtures { UMBRIEL_STATE_FIXTURES };

// N3-coverage §5, per page (main + MORE). quality lives on Amp + Cab: the header binds nothing (the frozen binding
// rule: the window binds only tunerMute and tunerReference, the pages everything else).
const std::map<Station, std::set<juce::String>>& expectedIds()
{
    static const std::map<Station, std::set<juce::String>> ids {
        { Station::input, { pid::input, pid::subHpf } },
        { Station::comp,
          { pid::compOn, pid::compAmount, pid::compStyle, pid::compMix, pid::compLowGuard, pid::compLowGuardHz, pid::compRatio,
            pid::compKnee, pid::compAttack, pid::compRelease, pid::compAutoRelease, pid::compScListen, pid::compAutoGain,
            pid::compOutput } },
        { Station::envFilter,
          { pid::envOn, pid::envSound, pid::envSweep, pid::envCutoff, pid::envResonance, pid::envMix, pid::envVoice,
            pid::envPoles, pid::envResponse, pid::envAttack, pid::envRelease, pid::envDirection, pid::envSensitivity,
            pid::envCurve, pid::envDetector, pid::envDetectorHpf, pid::envSaturation, pid::envBassKeep, pid::envOutput } },
        { Station::split,
          { pid::mode, pid::splitFreq, pid::blend, pid::levelLock, pid::cleanLpf, pid::ampHpf, pid::splitSlope,
            pid::splitOverlap, pid::alignPolarity, pid::alignRotateAuto, pid::alignRotate, pid::alignDelayAuto,
            pid::alignDelay } },
        { Station::ampCab,
          { pid::drive, pid::grunt, pid::attack, pid::ampLevel, pid::irEnabled, pid::cabPlacement, pid::fizzAuto,
            pid::fizzFreq, pid::lowGlue, pid::cleanLevel, pid::normalize, pid::quality } },
        { Station::eq,
          { pid::eqOn, pid::eqBass, pid::eqBassFreq, pid::eqLowMid, pid::eqLowMidFreq, pid::eqLowMidQ, pid::eqHighMid,
            pid::eqHighMidFreq, pid::eqHighMidQ, pid::eqTreble } },
        { Station::translate, { pid::translateAmount, pid::translateRange, pid::translateCharacter } },
        { Station::output,
          { pid::output, pid::outputMute, pid::limiterOn, pid::gateOn, pid::gateThreshold, pid::gateHysteresis,
            pid::gateRelease, pid::gateRange, pid::safeDi, pid::trueDi } },
    };
    return ids;
}

// The MORE folds (§5's MORE column).
const std::map<Station, std::set<juce::String>>& expectedMoreIds()
{
    static const std::map<Station, std::set<juce::String>> ids {
        { Station::comp,
          { pid::compRatio, pid::compKnee, pid::compAttack, pid::compRelease, pid::compAutoRelease, pid::compScListen,
            pid::compAutoGain, pid::compOutput } },
        { Station::envFilter,
          { pid::envVoice, pid::envPoles, pid::envResponse, pid::envAttack, pid::envRelease, pid::envDirection,
            pid::envSensitivity, pid::envCurve, pid::envDetector, pid::envDetectorHpf, pid::envSaturation, pid::envBassKeep,
            pid::envOutput } },
        { Station::split,
          { pid::splitSlope, pid::splitOverlap, pid::alignPolarity, pid::alignRotateAuto, pid::alignRotate,
            pid::alignDelayAuto, pid::alignDelay } },
        { Station::ampCab, { pid::normalize } },
        { Station::output, { pid::gateHysteresis, pid::gateRelease, pid::gateRange } },
    };
    return ids;
}

// Every BoundControl anywhere under a component, visible or not (a page's folded and key-row controls included).
void collectBound(juce::Component& c, std::vector<BoundControl*>& out)
{
    if (auto* bound = dynamic_cast<BoundControl*>(&c))
        out.push_back(bound);
    for (auto* child : c.getChildren())
        collectBound(*child, out);
}

std::unique_ptr<StationPage> makePage(Station station, UiModel& model)
{
    auto page = umbriel::ui::createStationPage(station, model);
    auto* typed = dynamic_cast<StationPage*>(page.get());
    if (typed != nullptr)
        page.release();
    std::unique_ptr<StationPage> result(typed);
    if (result != nullptr)
        result->setBounds(0, 0, StationPage::baseWidth, StationPage::baseHeight);
    return result;
}

juce::MouseEvent mouseAt(juce::Component& c, juce::Point<float> local,
                         juce::ModifierKeys mods = juce::ModifierKeys::leftButtonModifier)
{
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent(source, local, mods, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c,
                            now, local, now, 1, false);
}

class GestureCounter : public juce::AudioProcessorListener
{
public:
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin(juce::AudioProcessor*, int) override { ++begins; }
    void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int) override { ++ends; }
    int begins = 0, ends = 0;
};

struct ScratchDir
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-pages-test-" + juce::Uuid().toString());
    ScratchDir() { dir.createDirectory(); }
    ~ScratchDir() { dir.deleteRecursively(); }
};

void setPhysical(UmbrielProcessor& processor, const juce::String& id, float value)
{
    if (auto* p = processor.parameters.getParameter(id))
        p->setValueNotifyingHost(p->convertTo0to1(value));
}

float physical(UmbrielProcessor& processor, const juce::String& id)
{
    auto* p = processor.parameters.getParameter(id);
    return p != nullptr ? p->convertFrom0to1(p->getValue()) : 0.0f;
}

constexpr double engineRate = engine::Engine::engineRate;

// The response (dB) of an impulse response at hz, at the engine rate (direct DFT).
double responseDb(const std::vector<float>& h, double hz)
{
    const std::complex<double> rot = std::polar(1.0, -2.0 * juce::MathConstants<double>::pi * hz / engineRate);
    std::complex<double> ph(1.0, 0.0), sum(0.0, 0.0);
    for (size_t n = 0; n < h.size(); ++n)
    {
        sum += (double) h[n] * ph;
        ph *= rot;
        if ((n & 1023) == 1023)
            ph /= std::abs(ph);
    }
    return 20.0 * std::log10(juce::jmax(std::abs(sum), 1.0e-30));
}

class PagesTests : public juce::UnitTest
{
public:
    PagesTests() : juce::UnitTest("Station pages", "Pages") {}

    void runTest() override
    {
        bindingTests();
        moreTests();
        eqCurveTests();
        envGraphTests();
        phoneTests();
        slotTests();
        timerTests();
        inputTests();
        splitTests();
        ampCabTests();
        historyTests();
        headTests();
    }

private:
    void bindingTests()
    {
        beginTest("Each page binds exactly its N3-coverage list, every control to the parameter its ID names");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            std::map<juce::String, int> count;
            for (auto station : umbriel::ui::allStations)
            {
                auto page = makePage(station, model);
                expect(page != nullptr, "createStationPage returned no page for " + umbriel::ui::stationName(station));
                if (page == nullptr)
                    continue;
                std::vector<BoundControl*> found;
                collectBound(*page, found);
                expectEquals((int) found.size(), (int) page->getControls().size(),
                             umbriel::ui::stationName(station) + ": every control the page owns is on the page");
                std::set<juce::String> ids;
                for (auto* control : found)
                {
                    const auto id = control->getParameterId();
                    expect(ids.insert(id).second, id + " twice on the " + umbriel::ui::stationName(station) + " page");
                    ++count[id];
                    auto* parameter = processor.parameters.getParameter(id);
                    expect(parameter != nullptr && control->isBound() && control->getParameter() == parameter,
                           id + ": bound to the parameter its ID names");
                }
                const auto& expected = expectedIds().at(station);
                for (const auto& id : expected)
                    expect(ids.count(id) == 1, umbriel::ui::stationName(station) + " page is missing " + id);
                for (const auto& id : ids)
                    expect(expected.count(id) == 1, id + " doesn't belong on the " + umbriel::ui::stationName(station) + " page");
            }

            // The union over all pages: the registry minus the window's two tuner parameters, each exactly once.
            expectGreaterThan((int) count.size(), 0, "precondition: the pages bound something");
            for (const auto& spec : umbriel::params::registry)
            {
                const juce::String id(spec.id);
                const bool tuner = id == pid::tunerMute || id == pid::tunerReference;
                expectEquals(count[id], tuner ? 0 : 1, id + ": bound " + juce::String(count[id]) + " times across the pages");
            }
            expectEquals((int) count.size(), (int) umbriel::params::registry.size(), "the pages bind only registry IDs");
        }

        beginTest("A choice key selects its item through the bound control: one host gesture");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::comp, model);
            auto* control = page != nullptr ? page->findControl(pid::compStyle) : nullptr;
            auto* keys = control != nullptr ? dynamic_cast<umbriel::ui::ChoiceKeys*>(control->getParentComponent()) : nullptr;
            expect(keys != nullptr && keys->getNumKeys() == 3, "precondition: the Style keys");
            if (keys == nullptr || keys->getNumKeys() != 3)
                return;
            expect(!control->isVisible(), "the keys speak for the hidden bound control");
            GestureCounter gestures;
            processor.addListener(&gestures);
            keys->getKey(2).onClick(); // what a click (or Space on the key) runs
            processor.removeListener(&gestures);
            expectEquals(juce::roundToInt(physical(processor, pid::compStyle)), 2, "Clean selected");
            expectEquals(gestures.begins, 1);
            expectEquals(gestures.ends, 1);
            page->tick();
            expect(keys->getKey(2).getToggleState() && !keys->getKey(0).getToggleState(), "the key shows the selection");
        }
    }

    void moreTests()
    {
        beginTest("MORE folds hold N3-coverage's MORE lists; pages without one have no MORE key");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            for (auto station : umbriel::ui::allStations)
            {
                auto page = makePage(station, model);
                if (page == nullptr)
                    continue;
                const auto it = expectedMoreIds().find(station);
                std::set<juce::String> more;
                for (const auto& id : page->getMoreIds())
                    more.insert(id);
                if (it == expectedMoreIds().end())
                {
                    expect(page->getMoreButton() == nullptr && more.empty(), umbriel::ui::stationName(station) + " has no MORE");
                    continue;
                }
                expect(page->getMoreButton() != nullptr, umbriel::ui::stationName(station) + " has a MORE key");
                expect(more == it->second, umbriel::ui::stationName(station) + ": the MORE fold's controls");
                // Folded controls sit in the fold, hidden until it opens.
                auto* folded = page->findControl(*it->second.begin());
                expect(folded != nullptr && folded->getParentComponent() != page.get()
                           && !folded->getParentComponent()->isVisible() && !page->isMoreOpen(),
                       umbriel::ui::stationName(station) + ": folded controls sit in the closed fold");
                page->setMoreOpen(true);
                expect(page->isMoreOpen() && folded != nullptr && folded->getParentComponent()->isVisible(), "MORE opens the fold");
                page->setMoreOpen(false);
                expect(folded != nullptr && !folded->getParentComponent()->isVisible(), "and closes it");
            }
        }

        beginTest("The MORE key shows a dot exactly while something folded under it is off its default");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::comp, model);
            auto* more = page != nullptr ? page->getMoreButton() : nullptr;
            expect(more != nullptr, "precondition: Comp has MORE");
            if (more == nullptr)
                return;
            const juce::String dot = juce::CharPointer_UTF8("\xe2\x80\xa2");
            page->tickSlow();
            expect(!more->getButtonText().contains(dot), "all defaults: no dot (" + more->getButtonText() + ")");
            setPhysical(processor, pid::compAmount, 15.0f); // a main control: never dots MORE
            page->tickSlow();
            expect(!more->getButtonText().contains(dot), "a main control off its default doesn't dot MORE");
            setPhysical(processor, pid::compKnee, 3.0f);
            page->tickSlow();
            expect(more->getButtonText().contains(dot), "a folded control off its default dots MORE");
            expect(page->getMoreSummary().contains("Knee 3"), "the summary names the live value: " + page->getMoreSummary());
            setPhysical(processor, pid::compKnee, model.getDefaultValue(pid::compKnee));
            page->tickSlow();
            expect(!more->getButtonText().contains(dot), "back at default: the dot goes");
        }
    }

    void eqCurveTests()
    {
        beginTest("EQ curve: a drag writes gain and frequency, one gesture each; keyboard nudges are one gesture each");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::eq, model);
            auto* eq = dynamic_cast<umbriel::ui::EqPage*>(page.get());
            expect(eq != nullptr, "precondition: the EQ page");
            if (eq == nullptr)
                return;
            auto& curve = eq->getCurve();
            expect(curve.getWidth() > 200 && curve.getHeight() > 100, "precondition: the curve is laid out");
            const float gain0 = physical(processor, pid::eqLowMid), hz0 = physical(processor, pid::eqLowMidFreq);
            const auto start = curve.getPointPosition(1);

            GestureCounter gestures;
            processor.addListener(&gestures);
            curve.mouseDown(mouseAt(curve, start));
            curve.mouseDrag(mouseAt(curve, start + juce::Point<float>(60.0f, -40.0f)));
            curve.mouseDrag(mouseAt(curve, start + juce::Point<float>(80.0f, -50.0f)));
            curve.mouseUp(mouseAt(curve, start + juce::Point<float>(80.0f, -50.0f)));
            expectEquals(gestures.begins, 2, "one gesture for the gain, one for the frequency");
            expectEquals(gestures.ends, 2);
            expectGreaterThan(physical(processor, pid::eqLowMid), gain0 + 2.0f, "dragging up raised the gain");
            expectGreaterThan(physical(processor, pid::eqLowMidFreq), hz0 * 1.2f, "dragging right raised the frequency");
            expect(curve.getPointPosition(1).getDistanceFrom(start + juce::Point<float>(80.0f, -50.0f)) < 3.0f,
                   "the point follows the pointer");

            // A press away from every point starts nothing.
            gestures.begins = gestures.ends = 0;
            curve.mouseDown(mouseAt(curve, { 2.0f, 2.0f }));
            curve.mouseUp(mouseAt(curve, { 2.0f, 2.0f }));
            expectEquals(gestures.begins, 0);

            // Keys: 4 picks Treble, Up nudges its gain; Right does nothing (a fixed corner); 1 + Right moves the Bass corner.
            const float treble0 = physical(processor, pid::eqTreble);
            curve.keyPressed(juce::KeyPress('4'));
            expectEquals(curve.getSelectedPoint(), 3);
            curve.keyPressed(juce::KeyPress(juce::KeyPress::upKey));
            expectWithinAbsoluteError(physical(processor, pid::eqTreble), treble0 + 0.5f, 0.05f);
            expectEquals(gestures.begins, 1);
            expectEquals(gestures.ends, 1);
            curve.keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
            expectEquals(gestures.begins, 1, "Treble's corner is fixed");
            curve.keyPressed(juce::KeyPress('1'));
            const int corner0 = juce::roundToInt(physical(processor, pid::eqBassFreq));
            curve.keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
            expectEquals(juce::roundToInt(physical(processor, pid::eqBassFreq)), juce::jmin(2, corner0 + 1), "the Bass corner steps up");
            expectEquals(gestures.begins, 2);
            expectEquals(gestures.ends, 2);
            processor.removeListener(&gestures);
        }
    }

    void envGraphTests()
    {
        beginTest("Env filter graph follows the live cutoff source; at rest and fully open come from Cutoff and Sweep");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::envFilter, model);
            auto* env = dynamic_cast<umbriel::ui::EnvFilterPage*>(page.get());
            expect(env != nullptr, "precondition: the Env filter page");
            if (env == nullptr)
                return;
            float source = 640.0f;
            env->setCutoffSourceForTesting([&source] { return source; });
            setPhysical(processor, pid::envOn, 1.0f);
            setPhysical(processor, pid::envCutoff, 300.0f);
            setPhysical(processor, pid::envSweep, 3.0f);
            env->tick();
            expectWithinAbsoluteError(env->getResponse().getNowHz(), 640.0, 1.0, "now = the live cutoff");
            expectWithinAbsoluteError(env->getCutoffHistory().getLatest(), 640.0f, 1.0f, "cutoff over time");
            expectWithinAbsoluteError(env->getResponse().getRestHz(), 300.0, 2.0, "at rest = Cutoff");
            expectWithinAbsoluteError(env->getResponse().getOpenHz(), 2400.0, 20.0, "fully open = Cutoff x 2^Sweep");
            source = 1200.0f;
            env->tick();
            expectWithinAbsoluteError(env->getResponse().getNowHz(), 1200.0, 1.0, "follows the source");
            expectWithinAbsoluteError(env->getCutoffHistory().getLatest(), 1200.0f, 1.0f);
            setPhysical(processor, pid::envOn, 0.0f);
            env->tick();
            expectWithinAbsoluteError(env->getResponse().getNowHz(), 0.0, 0.01, "no live point while the filter is off");
        }

        beginTest("Env filter Sound keys draw each Sound's own shape: Funk band-pass, Growl deep low-pass");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::envFilter, model);
            auto* env = dynamic_cast<umbriel::ui::EnvFilterPage*>(page.get());
            expect(env != nullptr, "precondition: the Env filter page");
            if (env == nullptr)
                return;
            using Graph = umbriel::ui::graphs::EnvResponseGraph;
            const auto funk = env->soundShape(pid::envSoundFunk, false), growl = env->soundShape(pid::envSoundGrowl, false);
            expect(funk.bandPass && !growl.bandPass && growl.deep, "Funk band-pass, Growl deep low-pass");
            // Two octaves below the corner a band-pass cuts and a low-pass passes.
            expectLessThan(Graph::magnitudeDb(150.0, 600.0, funk), -6.0, "Funk's curve falls below its corner");
            expectGreaterThan(Graph::magnitudeDb(150.0, 600.0, growl), -1.0, "Growl's curve keeps the lows");
            expectEquals(env->getSoundKeys().getNumKeys(), 4);
            expectEquals(env->getSoundKeys().getKey(0).getButtonText(), juce::String("Funk"));
            expectEquals(env->getSoundKeys().getKey(1).getButtonText(), juce::String("Growl"));
        }

        beginTest("Env filter RESPONSE draws the DSP's own ladder: the drawn gain is the filter's measured wet gain");
        {
            namespace envf = umbriel::dsp::envf;
            using Graph = umbriel::ui::graphs::EnvResponseGraph;
            struct Case
            {
                envf::Sound sound;
                double cutoffHz, resonance, bassKeep;
            };
            int compared = 0;
            double worst = 0.0;
            juce::String worstAt;
            // Growl (LP4) at full resonance, Funk (BP2), Tuba; and a low cutoff where the ring cap lowers k.
            for (const auto& c : { Case { envf::Sound::growl, 500.0, 8.0, 1.0 }, Case { envf::Sound::funk, 300.0, 7.0, 1.0 },
                                   Case { envf::Sound::tuba, 900.0, 5.0, 0.4 }, Case { envf::Sound::growl, 40.0, 8.0, 0.0 } })
            {
                auto settings = envf::soundDefaults(c.sound);
                settings.sweepOct = 0.0; // a static filter at Cutoff
                settings.cutoffHz = c.cutoffHz;
                settings.resonance = c.resonance;
                settings.bassKeep = c.bassKeep;
                settings.mix = 1.0;
                settings.outputDb = 0.0;
                envf::EnvelopeFilter filter;
                filter.setSettings(settings);
                filter.setCalibration({});
                filter.prepare(engineRate, 4096);
                constexpr float amplitude = 1.0e-5f; // far below the loudest note: the linear (small-signal) ladder
                std::vector<float> h((size_t) 1 << 17, 0.0f);
                h[0] = amplitude;
                for (size_t p = 0; p < h.size(); p += 4096)
                    filter.process(h.data() + p, nullptr, 4096);
                for (auto& v : h)
                    v /= amplitude;

                Graph::Shape shape;
                shape.bandPass = settings.voicing == envf::Voicing::bandPass;
                shape.deep = settings.slope == envf::Slope::deep;
                shape.resonance = settings.resonance;
                shape.saturation = settings.saturation;
                shape.bassKeep = settings.bassKeep;
                for (int i = 0; i <= 60; ++i)
                {
                    const double hz = 30.0 * std::pow(2.0, i / 8.0); // 30 Hz .. 5.8 kHz, 1/8 octave
                    const double drawn = Graph::magnitudeDb(hz, c.cutoffHz, shape), measured = responseDb(h, hz);
                    if (measured < -60.0)
                        continue;
                    ++compared;
                    if (std::abs(drawn - measured) > worst)
                    {
                        worst = std::abs(drawn - measured);
                        worstAt = juce::String(hz, 1) + " Hz, fc " + juce::String(c.cutoffHz) + " (drawn "
                                  + juce::String(drawn, 2) + ", measured " + juce::String(measured, 2) + ")";
                    }
                }
            }
            logMessage("  worst " + juce::String(worst, 3) + " dB at " + worstAt);
            expectGreaterThan(compared, 150, "precondition: points compared");
            expectLessThan(worst, 0.2, "drawn vs measured at " + worstAt);
        }
    }

    void phoneTests()
    {
        beginTest("Phone preview is hold-to-listen: on while held, off on release, focus loss, hiding and closing; never saved");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::translate, model);
            auto* translate = dynamic_cast<umbriel::ui::TranslatePage*>(page.get());
            expect(translate != nullptr, "precondition: the Translate page");
            if (translate == nullptr)
                return;
            page->setVisible(true);
            auto& key = translate->getPhoneKey();
            expect(!processor.getPhonePreview(), "precondition: off");
            expect(translate->getPhoneNote().getText().contains("Affects the output"), translate->getPhoneNote().getText());

            key.mouseDown(mouseAt(key, { 5.0f, 5.0f }));
            expect(processor.getPhonePreview(), "on while held");
            expect(translate->getPhoneNote().getText().contains("changes the output"), "the honest note while on");
            key.mouseUp(mouseAt(key, { 5.0f, 5.0f }, {}));
            expect(!processor.getPhonePreview(), "off on release");

            key.mouseDown(mouseAt(key, { 5.0f, 5.0f }));
            expect(processor.getPhonePreview());
            key.focusLost(juce::Component::focusChangedDirectly);
            expect(!processor.getPhonePreview(), "off on focus loss");

            key.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey));
            expect(processor.getPhonePreview(), "Space holds it too");
            page->setVisible(false);
            expect(!processor.getPhonePreview(), "off when the page hides");

            page->setVisible(true);
            key.mouseDown(mouseAt(key, { 5.0f, 5.0f }));
            expect(processor.getPhonePreview());
            juce::MemoryBlock saved;
            processor.getStateInformation(saved);
            page.reset();
            expect(!processor.getPhonePreview(), "off when the page is destroyed");

            UmbrielProcessor restored;
            restored.setStateInformation(saved.getData(), (int) saved.getSize());
            expect(!restored.getPhonePreview(), "a session saved mid-hold doesn't restore it on");
        }

        beginTest("Phone preview turns off when the page stops showing without being hidden itself");
        {
            // A page host may switch stations by hiding a wrapper or removing the page (kept alive) from its parent.
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::translate, model);
            auto* translate = dynamic_cast<umbriel::ui::TranslatePage*>(page.get());
            if (translate == nullptr)
                return expect(false, "precondition: the Translate page");
            juce::Component outer, wrapper;
            outer.setBounds(0, 0, StationPage::baseWidth, StationPage::baseHeight);
            outer.addToDesktop(0);
            outer.setVisible(true);
            wrapper.setVisible(true);
            outer.addChildComponent(wrapper);
            wrapper.addAndMakeVisible(*page);
            auto& key = translate->getPhoneKey();
            expect(page->isPageShown(), "precondition: shown inside its host");

            key.mouseDown(mouseAt(key, { 5.0f, 5.0f }));
            expect(processor.getPhonePreview(), "precondition: on while held");
            wrapper.setVisible(false);
            expect(!processor.getPhonePreview(), "off when the page's wrapper hides");
            expect(page->isVisible(), "the page itself stayed visible");
            wrapper.setVisible(true);
            key.mouseDown(mouseAt(key, { 5.0f, 5.0f }));
            expect(processor.getPhonePreview(), "precondition: on again");
            outer.setVisible(false);
            expect(!processor.getPhonePreview(), "off when the window two levels up hides");

            outer.setVisible(true);
            key.mouseDown(mouseAt(key, { 5.0f, 5.0f }));
            expect(processor.getPhonePreview(), "precondition: on again");
            wrapper.removeChildComponent(page.get());
            expect(!processor.getPhonePreview(), "off when the page is removed from its parent (still alive)");

            wrapper.addAndMakeVisible(*page);
            key.mouseDown(mouseAt(key, { 5.0f, 5.0f }));
            expect(processor.getPhonePreview(), "precondition: on after re-adding");
            outer.removeChildComponent(&wrapper);
            expect(!processor.getPhonePreview(), "off when its wrapper is detached");
            key.mouseUp(mouseAt(key, { 5.0f, 5.0f }, {}));
        }

        beginTest("Translate page: one audibility readout (no \"without Translate\"), no ON key");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::translate, model);
            auto* translate = dynamic_cast<umbriel::ui::TranslatePage*>(page.get());
            if (translate == nullptr)
                return expect(false, "precondition: the Translate page");
            page->tickSlow();
            expect(translate->getPhoneReadout().getText().contains("audible on phone"), translate->getPhoneReadout().getText());
            expect(!translate->getPhoneReadout().getText().contains("without"));
            for (auto* control : page->getControls())
                expect(control->getShape() != BoundControl::Shape::toggle, "Translate has no on/off parameter");
        }
    }

    static std::unique_ptr<UmbrielProcessor> preparedProcessor(const juce::File& storeRoot)
    {
        auto processor = std::make_unique<UmbrielProcessor>();
        processor->getModelStore().setRoot(storeRoot);
        processor->setRateAndBufferSizeDetails(48000.0, 512);
        processor->prepareToPlay(48000.0, 512);
        return processor;
    }

    void slotTests()
    {
        using State = UiModel::SlotState;
        beginTest("Amp + Cab slot cards show the missing, failed and changed states");
        {
            ScratchDir scratch;
            // Missing: the fixture session's capture isn't on this machine.
            {
                juce::MemoryBlock blob;
                expect(stateFixtures.getChildFile("session-schema0.bin").loadFileAsData(blob) && blob.getSize() > 8,
                       "precondition: state fixture");
                auto processor = preparedProcessor(scratch.dir.getChildFile("store-m"));
                processor->setStateInformation(blob.getData(), (int) blob.getSize());
                UiModel model(*processor);
                auto page = makePage(Station::ampCab, model);
                auto* amp = dynamic_cast<umbriel::ui::AmpCabPage*>(page.get());
                expect(amp != nullptr, "precondition: the Amp + Cab page");
                if (amp == nullptr)
                    return;
                page->tickSlow();
                auto& card = amp->getSlotView(Slot::model);
                expect(card.getState() == State::missing, "missing");
                expectEquals(card.getLoadButton().getButtonText(), juce::String("Locate..."));
                expect(card.getActionButton().isVisible() && card.getActionButton().getButtonText() == "Reconnect");
            }
            // Failed: the session's file is there but isn't a model.
            {
                const auto broken = scratch.dir.getChildFile("broken.nam");
                broken.replaceWithText("{ not a model");
                juce::XmlElement xml("UmbrielBass");
                xml.setAttribute("schemaVersion", 1);
                auto* slot = xml.createNewChildElement("Slot");
                slot->setAttribute("name", "amp");
                slot->setAttribute("path", broken.getFullPathName());
                slot->setAttribute("fileHint", "broken.nam");
                juce::MemoryBlock blob;
                juce::AudioProcessor::copyXmlToBinary(xml, blob);
                auto processor = preparedProcessor(scratch.dir.getChildFile("store-f"));
                processor->setStateInformation(blob.getData(), (int) blob.getSize());
                UiModel model(*processor);
                auto page = makePage(Station::ampCab, model);
                auto* amp = dynamic_cast<umbriel::ui::AmpCabPage*>(page.get());
                if (amp == nullptr)
                    return expect(false, "precondition: the Amp + Cab page");
                page->tickSlow();
                auto& card = amp->getSlotView(Slot::model);
                expect(card.getState() == State::failed, "failed");
                expectEquals(card.getLoadButton().getButtonText(), juce::String("Locate..."));
            }
            // Changed: a different file sits at the saved path; "Use this file" accepts it.
            {
                const auto ampFile = scratch.dir.getChildFile("files").getChildFile("Amp.nam");
                ampFile.getParentDirectory().createDirectory();
                expect(exampleModels.getChildFile("A2.nam").copyFileTo(ampFile), "precondition: copy the capture");
                juce::MemoryBlock blob;
                {
                    auto first = preparedProcessor(scratch.dir.getChildFile("store-a"));
                    expectEquals(first->loadFile(Slot::model, ampFile), juce::String(), "precondition: the capture loads");
                    first->getStateInformation(blob);
                }
                expect(exampleModels.getChildFile("wavenet.nam").copyFileTo(ampFile), "precondition: replace the file");
                auto processor = preparedProcessor(scratch.dir.getChildFile("store-b"));
                processor->setStateInformation(blob.getData(), (int) blob.getSize());
                UiModel model(*processor);
                auto page = makePage(Station::ampCab, model);
                auto* amp = dynamic_cast<umbriel::ui::AmpCabPage*>(page.get());
                if (amp == nullptr)
                    return expect(false, "precondition: the Amp + Cab page");
                page->tickSlow();
                auto& card = amp->getSlotView(Slot::model);
                expect(card.getState() == State::changed && card.isChangedBadgeShown(), "changed, with the badge");
                expectEquals(card.getActionButton().getButtonText(), juce::String("Use this file"));
                amp->runSlotAction(Slot::model);
                expect(card.getState() == State::loaded && !card.isChangedBadgeShown(), "Use this file accepts it");
                auto* quality = amp->findControl(pid::quality);
                expect(quality != nullptr && !quality->isEnabled(), "Full/Lite is A2-only (the file is now a WaveNet)");
            }
        }
    }

    void timerTests()
    {
        beginTest("A page's UI timer runs only while the page is shown: hidden, a hidden ancestor or detached stops it");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            for (auto station : umbriel::ui::allStations)
            {
                auto page = makePage(station, model);
                if (page == nullptr)
                    continue;
                const auto name = umbriel::ui::stationName(station);
                juce::Component outer, wrapper; // a page host: an on-screen view and a per-station wrapper
                outer.setBounds(0, 0, StationPage::baseWidth, StationPage::baseHeight);
                outer.addToDesktop(0);
                outer.setVisible(true);
                wrapper.setVisible(true);
                outer.addChildComponent(wrapper);
                wrapper.addChildComponent(*page);
                expect(!page->isTicking(), name + ": a new (hidden) page doesn't tick");
                page->setVisible(true);
                expect(page->isTicking(), name + ": ticks while visible");
                page->setVisible(false);
                expect(!page->isTicking(), name + ": stops when hidden");

                page->setVisible(true);
                wrapper.setVisible(false); // not a window: no hierarchy change, only its own visibility
                expect(!page->isTicking(), name + ": stops when its wrapper hides");
                wrapper.setVisible(true);
                expect(page->isTicking(), name + ": restarts when the wrapper shows again");
                outer.setVisible(false);
                expect(!page->isTicking(), name + ": stops when the window hides");
                outer.setVisible(true);
                expect(page->isTicking(), name + ": restarts when the window shows again");
                wrapper.removeChildComponent(page.get());
                expect(!page->isTicking(), name + ": stops when removed from its parent");
                expect(!page->isPageShown(), name + ": a detached page isn't shown, even while visible");
                wrapper.addChildComponent(*page);
                expect(page->isTicking(), name + ": restarts when re-added");
                outer.removeChildComponent(&wrapper);
                expect(!page->isTicking(), name + ": stops when its wrapper is detached");
                outer.addChildComponent(wrapper);
                expect(page->isTicking(), name + ": the re-attached wrapper is watched again");
                outer.setVisible(false);
                expect(!page->isTicking(), name + ": ... including its ancestors");
                outer.setVisible(true);
                expect(page->isTicking(), name + ": precondition: ticking on screen");
                outer.removeFromDesktop(); // JUCE sends no hierarchy change for this
                page->tick();              // the timer's next tick
                expect(!page->isTicking(), name + ": stops at the next tick when the window goes off screen");
            }
        }
    }

    void inputTests()
    {
        beginTest("Input page: the calibration status line and CALIBRATE ask through the UiModel");
        {
            // The machine's own profile selection is read, never changed: the line must describe whatever is active.
            UmbrielProcessor processor;
            UiModel model(processor);
            int requests = 0;
            model.onCalibrateRequested = [&requests] { ++requests; };
            auto page = makePage(Station::input, model);
            auto* input = dynamic_cast<umbriel::ui::InputPage*>(page.get());
            if (input == nullptr)
                return expect(false, "precondition: the Input page");
            page->tickSlow();
            const auto status = model.getCalibrationStatus();
            expectEquals(input->getStatusLabel().getText(), UiModel::describeCalibration(status));
            expectEquals(input->getCalibrateButton().getButtonText(),
                         juce::String(status.calibrated ? "CALIBRATE AGAIN" : "CALIBRATE"));
            input->getCalibrateButton().onClick();
            expectEquals(requests, 1, "CALIBRATE requests the Calibrate dialog");

            UiModel::CalibrationStatus uncalibrated;
            expect(UiModel::describeCalibration(uncalibrated).startsWith("Not calibrated"));

            UiModel::CalibrationStatus calibrated;
            calibrated.calibrated = true;
            calibrated.profileName = "Jazz";
            calibrated.gainDb = 6.5;
            calibrated.loudestPeakDb = -12.0;
            expectEquals(UiModel::describeCalibration(calibrated),
                         juce::String("Calibrated for Jazz: gain +6.5 dB, loudest note at -12.0 dBFS"));
        }

        beginTest("Input page: picking \"Calibrate new bass...\" asks for the dialog and the picker goes back to the active profile");
        {
            // Reads the machine's profiles, never changes the selection (the dialog is the test's counter).
            UmbrielProcessor processor;
            UiModel model(processor);
            int requests = 0;
            model.onCalibrateRequested = [&requests] { ++requests; };
            auto page = makePage(Station::input, model);
            auto* input = dynamic_cast<umbriel::ui::InputPage*>(page.get());
            if (input == nullptr)
                return expect(false, "precondition: the Input page");
            auto& box = input->getProfileBox();
            const int calibrateNew = box.getNumItems() - 1;
            expectEquals(box.getItemText(calibrateNew), juce::String("Calibrate new bass..."), "precondition: the last item");
            const int active = box.getSelectedItemIndex();
            expect(juce::isPositiveAndBelow(active, calibrateNew), "precondition: the active profile is shown");
            const auto activeId = model.getActiveProfileId();
            for (int pick = 1; pick <= 2; ++pick)
            {
                box.setSelectedItemIndex(calibrateNew, juce::sendNotificationSync);
                expectEquals(requests, pick, "each pick asks for the Calibrate dialog (the second fires too)");
                expectEquals(box.getSelectedItemIndex(), active, "the picker shows the active profile again");
                page->tickSlow();
                expectEquals(box.getSelectedItemIndex(), active, "... and keeps showing it on the next refresh");
            }
            expectEquals(model.getActiveProfileId(), activeId, "the selection didn't change");
        }
    }

    void splitTests()
    {
        beginTest("Split page: Blend stays live in Split mode (the band balance); the Blend filters only in Blend mode");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::split, model);
            if (page == nullptr)
                return expect(false, "precondition: the Split page");
            auto* blend = page->findControl(pid::blend);
            auto* cleanLpf = page->findControl(pid::cleanLpf);
            auto* ampHpf = page->findControl(pid::ampHpf);
            if (blend == nullptr || cleanLpf == nullptr || ampHpf == nullptr)
                return expect(false, "precondition: Blend and the Blend filters are on the Split page");
            for (const int mode : { pid::modeSplit, pid::modeBlend, pid::modeAmp, pid::modeDi })
            {
                setPhysical(processor, pid::mode, (float) mode);
                expectEquals(juce::roundToInt(physical(processor, pid::mode)), mode, "precondition: the mode is set");
                page->tickSlow();
                const auto name = "mode " + juce::String(mode);
                expect(blend->isEnabled(), name + ": Blend is enabled");
                expect(cleanLpf->isEnabled() == (mode == pid::modeBlend), name + ": Clean LPF only in Blend mode");
                expect(ampHpf->isEnabled() == (mode == pid::modeBlend), name + ": Amp HPF only in Blend mode");
            }
        }
    }

    void ampCabTests()
    {
        beginTest("Amp + Cab: MORE folds over the voicing graph only; the cards and every main control stay visible");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::ampCab, model);
            auto* amp = dynamic_cast<umbriel::ui::AmpCabPage*>(page.get());
            if (amp == nullptr)
                return expect(false, "precondition: the Amp + Cab page");
            auto* normalize = page->findControl(pid::normalize);
            if (normalize == nullptr)
                return expect(false, "precondition: Level match is on the page");
            auto& voicing = amp->getVoicingGraph();
            expect(voicing.isVisible(), "the voicing graph shows with MORE closed");
            page->setMoreOpen(true);
            expect(!voicing.isVisible(), "MORE takes the graph's place");
            const auto foldArea = page->getLocalArea(normalize->getParentComponent(),
                                                     normalize->getParentComponent()->getLocalBounds());
            expect(normalize->isShowing() || normalize->isVisible(), "Level match is shown in the fold");
            for (auto slot : { Slot::model, Slot::ir })
            {
                auto& card = amp->getSlotView(slot);
                const auto area = page->getLocalArea(&card, card.getLocalBounds());
                expect(card.isVisible() && !area.isEmpty() && page->getLocalBounds().contains(area), "a slot card stays visible");
                expect(!area.intersects(foldArea), "the fold doesn't cover a slot card");
            }
            for (auto* control : page->getControls())
            {
                if (control == normalize)
                    continue;
                const auto id = control->getParameterId();
                const auto area = page->getLocalArea(control, control->getLocalBounds());
                expect(control->isVisible() && !area.isEmpty(), id + " stays visible while MORE is open");
                expect(!area.intersects(foldArea), id + " isn't under the fold");
            }
            page->setMoreOpen(false);
            expect(voicing.isVisible(), "the graph comes back");
        }

        beginTest("Amp + Cab voicing graph: the engine's Grunt and Attack shelves and Fizz low-pass, fed live");
        {
            using Graph = umbriel::ui::graphs::AmpVoicingGraph;
            // The drawn curve is the engine's filters' measured response.
            double worst = 0.0;
            juce::String worstAt;
            int compared = 0;
            for (const auto& [grunt, attack, fizzOn, fizzHz] : { std::tuple { 6.0, -4.0, true, 5500.0 },
                                                                  std::tuple { -6.0, 9.0, false, 20000.0 },
                                                                  std::tuple { 9.0, 3.0, true, 2000.0 } })
            {
                umbriel::dsp::Shelf low { umbriel::dsp::Shelf::Type::low, engine::SplitPath::gruntHz };
                umbriel::dsp::Shelf high { umbriel::dsp::Shelf::Type::high, engine::SplitPath::attackHz };
                umbriel::dsp::FizzLpf fizz;
                low.setGainDbImmediate(grunt);
                high.setGainDbImmediate(attack);
                low.prepare(engineRate, 4096);
                high.prepare(engineRate, 4096);
                fizz.prepare(engineRate, 4096);
                fizz.setCutoffImmediate(fizzHz);
                std::vector<float> h((size_t) 1 << 15, 0.0f);
                h[0] = 1.0f;
                for (size_t p = 0; p < h.size(); p += 4096)
                {
                    low.process(h.data() + p, 4096);
                    high.process(h.data() + p, 4096);
                    if (fizzOn)
                        fizz.process(h.data() + p, 4096);
                }
                for (int i = 0; i <= 80; ++i)
                {
                    const double hz = 20.0 * std::pow(1000.0, i / 80.0); // 20 Hz .. 20 kHz
                    const double drawn = Graph::magnitudeDb(hz, grunt, attack, fizzOn, fizzHz), measured = responseDb(h, hz);
                    ++compared;
                    if (std::abs(drawn - measured) > worst)
                    {
                        worst = std::abs(drawn - measured);
                        worstAt = juce::String(hz, 1) + " Hz (drawn " + juce::String(drawn, 2) + ", measured "
                                  + juce::String(measured, 2) + ")";
                    }
                }
            }
            logMessage("  worst " + juce::String(worst, 4) + " dB at " + worstAt);
            expectEquals(compared, 243, "precondition: points compared");
            expectLessThan(worst, 0.05, "drawn vs measured at " + worstAt);

            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::ampCab, model);
            auto* amp = dynamic_cast<umbriel::ui::AmpCabPage*>(page.get());
            if (amp == nullptr)
                return expect(false, "precondition: the Amp + Cab page");
            auto& voicing = amp->getVoicingGraph();
            setPhysical(processor, pid::grunt, 6.0f);
            setPhysical(processor, pid::attack, -3.0f);
            setPhysical(processor, pid::fizzAuto, 1.0f);
            page->tick();
            expectWithinAbsoluteError(voicing.getGruntDb(), (double) physical(processor, pid::grunt), 1.0e-6, "Grunt fed");
            expectWithinAbsoluteError(voicing.getAttackDb(), (double) physical(processor, pid::attack), 1.0e-6, "Attack fed");
            expectWithinAbsoluteError(physical(processor, pid::grunt), 6.0f, 0.1f, "precondition: Grunt set");
            expect(voicing.isFizzOn(), "Fizz Auto with no cab in the path: on");
            expectWithinAbsoluteError(voicing.getFizzHz(), engine::SplitPath::fizzAutoHz, 1.0e-6, "... at 5.5 kHz");
            setPhysical(processor, pid::fizzAuto, 0.0f);
            setPhysical(processor, pid::fizzFreq, 20000.0f);
            page->tick();
            expect(!voicing.isFizzOn(), "Manual at 20 kHz: off");
            setPhysical(processor, pid::fizzFreq, 8000.0f);
            page->tick();
            expect(voicing.isFizzOn(), "Manual below 20 kHz: on");
            expectWithinAbsoluteError(voicing.getFizzHz(), (double) physical(processor, pid::fizzFreq), 1.0e-6, "at Fizz");
        }
    }

    void historyTests()
    {
        beginTest("History graphs don't repaint while the value they show doesn't change (idle pages cost nothing)");
        {
            umbriel::ui::graphs::HistoryGraph graph("H", "", -60.0f, 0.0f, false,
                                                    [](float v) { return juce::String(juce::roundToInt(v)); }, 10);
            for (int i = 0; i < 30; ++i)
                graph.push(-60.0f);
            expectEquals(graph.getRepaintRequests(), 10, "repaints while the buffer fills, then stops");
            graph.push(-20.0f);
            expectEquals(graph.getRepaintRequests(), 11, "a new value repaints");
            for (int i = 0; i < 9; ++i)
                graph.push(-20.0f);
            expectEquals(graph.getRepaintRequests(), 20, "repaints while the old value scrolls out");
            graph.push(-20.0f);
            expectEquals(graph.getRepaintRequests(), 20, "then stops again");

            // On a page: the Comp's GR history with no signal (GR 0) stops repainting once full.
            UmbrielProcessor processor;
            UiModel model(processor);
            auto page = makePage(Station::comp, model);
            auto* comp = dynamic_cast<umbriel::ui::CompPage*>(page.get());
            if (comp == nullptr)
                return expect(false, "precondition: the Comp page");
            for (int i = 0; i < 200; ++i)
                page->tick();
            const int settled = comp->getGrHistory().getRepaintRequests();
            expect(settled > 0, "precondition: the history was fed");
            for (int i = 0; i < 200; ++i)
                page->tick();
            expectEquals(comp->getGrHistory().getRepaintRequests(), settled, "an idle GR history doesn't repaint");
        }
    }

    // F3: N3 shows the head's ON latch alone, on the title's line, with no small "On" caption above it.
    void headTests()
    {
        beginTest("Page heads: the ON latch alone (no caption), centred on the head's line, inside the head");
        UmbrielProcessor processor;
        UiModel model(processor);
        int heads = 0;
        for (auto station : umbriel::ui::allStations)
        {
            auto page = makePage(station, model);
            if (page == nullptr)
                return expect(false, "precondition: every station has a page");
            auto* head = page->getHeadControl();
            if (head == nullptr)
                continue;
            ++heads;
            const auto where = " (" + umbriel::ui::stationName(station) + ")";
            expect(head->isBound() && head->getShape() == BoundControl::Shape::toggle, "precondition: a bound latch" + where);
            int labels = 0;
            for (auto* child : head->getChildren())
                if (auto* label = dynamic_cast<juce::Label*>(child))
                {
                    ++labels;
                    expect(label->getText().isEmpty(), "no caption above the latch, found \"" + label->getText() + "\"" + where);
                }
            expectEquals(labels, 1, "precondition: the control's caption label was found" + where);
            expect(head->getTitle().isNotEmpty(), "the latch still names its parameter for screen readers" + where);

            auto& latch = head->getToggle();
            const auto area = page->getLocalArea(&latch, latch.getLocalBounds());
            expect(latch.isVisible() && !area.isEmpty(), "the latch shows" + where);
            expect(area.getY() >= 0 && area.getBottom() <= StationPage::headHeight,
                   "the latch sits inside the head: " + area.toString() + where);
            expectWithinAbsoluteError(area.getCentreY(), StationPage::headHeight / 2, 2,
                                      "the latch is on the head's centre line: " + area.toString() + where);
            expect(head->getBounds().getY() >= 0 && head->getBounds().getBottom() <= StationPage::headHeight,
                   "the head control stays inside the head: " + head->getBounds().toString() + where);
        }
        expectEquals(heads, 3, "precondition: Comp, Env filter and EQ have a head latch");
    }
};

static PagesTests pagesTests;
} // namespace
