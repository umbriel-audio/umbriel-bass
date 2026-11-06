// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Shared names for the N3 editor (the "frame + slots" tab layout): the stations of the chain row, the style hooks the
// LookAndFeel reads, and the page factory. Frozen so the look, the structure and the pages can be built separately.

#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

namespace umbriel::ui
{
class UiModel;

// Every station and effect chip that opens a page, in signal order.
enum class Station
{
    input,
    comp,
    envFilter,
    split,
    ampCab, // the amp band (capture, cab) and the clean band
    eq,
    translate,
    output,
};
inline constexpr Station allStations[] { Station::input, Station::comp,  Station::envFilter, Station::split,
                                         Station::ampCab, Station::eq, Station::translate, Station::output };

inline juce::String stationName(Station s)
{
    switch (s)
    {
        case Station::input: return "Input";
        case Station::comp: return "Comp";
        case Station::envFilter: return "Env filter";
        case Station::split: return "Split";
        case Station::ampCab: return "Amp + Cab";
        case Station::eq: return "EQ";
        case Station::translate: return "Translate";
        case Station::output: return "Output";
    }
    return {};
}

// A station's full page (shown below the chain row while its station is selected). Every page holds the bound
// controls for its parameters, so a page exists (hidden) even while another one is shown.
std::unique_ptr<juce::Component> createStationPage(Station station, UiModel& model);

// Style hooks: components carry a property the LookAndFeel reads; no LookAndFeel subclass knowledge needed.
namespace style
{
    inline const juce::Identifier knobSizeProperty { "umbriel.knobSize" };
    inline const juce::Identifier keyKindProperty { "umbriel.keyKind" };

    enum class KnobSize
    {
        large,  // daily controls on pages (Sweep, Drive, Amount, Output level...)
        medium, // page controls
        small,  // station mini controls, set-and-forget, lanes
    };
    inline void setKnobSize(juce::Slider& slider, KnobSize size)
    {
        slider.getProperties().set(knobSizeProperty, (int) size);
    }
    inline KnobSize getKnobSize(const juce::Component& c)
    {
        return (KnobSize) (int) c.getProperties().getWithDefault(knobSizeProperty, (int) KnobSize::medium);
    }

    enum class KeyKind
    {
        key,   // machined key (Save, Load..., More)
        latch, // key with a lamp (On, IR, Mute, Full/Lite)
        chip,  // an effect chip on the chain row
        tab,   // a station name on the chain row that opens its page
    };
    inline void setKeyKind(juce::Button& button, KeyKind kind) { button.getProperties().set(keyKindProperty, (int) kind); }
    inline KeyKind getKeyKind(const juce::Component& c)
    {
        return (KeyKind) (int) c.getProperties().getWithDefault(keyKindProperty, (int) KeyKind::key);
    }
} // namespace style
} // namespace umbriel::ui
