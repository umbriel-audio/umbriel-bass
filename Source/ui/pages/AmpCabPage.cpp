// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Pages.h"

#include "../MainPanel.h" // the component IDs the panel looks the cards up by

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;
using Shape = BoundControl::Shape;
} // namespace

// Amp + Cab (N3-coverage §5, G4/G9/G10/G11): Amp: Drive (big), Grunt, Attack, Amp level; Clean band: Low Glue + its
// gain reduction, Clean level; Cab: IR on, Cab on (placement), Fizz Auto + Fizz; Capture: Quality (Full/Lite, A2
// only). The capture card (every slot state, TONE3000 entry / info / recovery) and the Cab IR card sit in the right
// column above the amp-band voicing graph; MORE (Level match) folds over the graph only, so the cards and every main
// control stay in place while it is open.
AmpCabPage::AmpCabPage(UiModel& m) : StationPage(m, Station::ampCab, "the capture on the amp band, and the clean band beside it"),
                                     loader(m)
{
    auto& drive = bind(pid::drive, "Drive", style::KnobSize::large);
    auto& grunt = bind(pid::grunt, "Grunt");
    auto& attack = bind(pid::attack, "Attack");
    auto& ampLevel = bind(pid::ampLevel, "Amp level");
    addSection("Amp", { item(drive), item(grunt), item(attack), item(ampLevel) }, Token::bandAmp);
    auto& glue = bind(pid::lowGlue, "Low Glue", style::KnobSize::small);
    auto& cleanLevel = bind(pid::cleanLevel, "Clean level", style::KnobSize::small);
    glueMeter.setTitle("Low Glue gain reduction");
    glueLabel.setFont(juce::FontOptions(14.0f));
    glueLabel.setJustificationType(juce::Justification::centred);
    auto& gr = make<Cell>();
    gr.addAndMakeVisible(glueLabel);
    gr.addAndMakeVisible(glueMeter);
    gr.layout = [this](juce::Rectangle<int> r)
    {
        r.removeFromTop(20);
        glueLabel.setBounds(r.removeFromTop(22));
        glueMeter.setBounds(r.removeFromTop(10));
    };
    addSection("Clean band", { item(glue), item(gr, 96, 88), item(cleanLevel) }, Token::bandClean);

    // Second row: the cab's controls, and Quality (it belongs to the capture).
    auto& irOn = bind(pid::irEnabled, "IR");
    auto& placement = bind(pid::cabPlacement, "Cab on");
    auto& fizzAuto = bind(pid::fizzAuto, "Fizz auto");
    auto& fizz = bind(pid::fizzFreq, "Fizz", style::KnobSize::small);
    addSection("Cab", { item(irOn), item(placement), item(fizzAuto), item(fizz) });
    auto& quality = bind(pid::quality, "Quality");
    qualityNote.setFont(juce::FontOptions(13.0f));
    qualityNote.setJustificationType(juce::Justification::centredLeft);
    qualityNote.setMinimumHorizontalScale(1.0f);
    auto& noteCell = make<Cell>();
    noteCell.addAndMakeVisible(qualityNote);
    noteCell.layout = [this](juce::Rectangle<int> r) { qualityNote.setBounds(r.withTrimmedTop(18)); };
    addSection("Capture", { item(quality), item(noteCell, 150, 58) });

    // The cards (right column, always shown). The main panel finds them by component ID for its slot refreshes.
    captureSlot.setComponentID(MainPanel::captureSlotId);
    cabSlot.setComponentID(MainPanel::cabSlotId);
    captureSlot.enableTone3000(model, UiModel::Slot::model); // the TONE3000 entry and the loaded tone's info
    addAndMakeVisible(captureSlot);
    addAndMakeVisible(cabSlot);
    for (auto slot : { UiModel::Slot::model, UiModel::Slot::ir })
    {
        auto& view = getSlotView(slot);
        view.getLoadButton().onClick = [this, slot] { loader.choose(slot, [this] { tickSlow(); }); };
        view.getClearButton().onClick = [this, slot]
        {
            model.clear(slot);
            tickSlow();
        };
        view.getActionButton().onClick = [this, slot] { runSlotAction(slot); };
    }

    addMore({ { pid::normalize, "Level match", Shape::toggle } }, { pid::normalize });
    setLeftWidth(708); // Amp + Clean band in one row, Cab + Capture in the next
    setGraph(voicing);
    tickSlow();
}

juce::Rectangle<int> AmpCabPage::layoutRightColumn(juce::Rectangle<int> area)
{
    auto cardRow = area.removeFromTop(150);
    // The capture card needs the room for its TONE3000 row (entry + "Open on TONE3000" beside the buttons).
    captureSlot.setBounds(cardRow.removeFromLeft(juce::jmax(cardRow.getWidth() * 4 / 7, 344)));
    cardRow.removeFromLeft(12);
    cabSlot.setBounds(cardRow);
    area.removeFromTop(10);
    return area;
}

void AmpCabPage::runSlotAction(UiModel::Slot slot)
{
    const auto state = model.getSlotInfo(slot).state;
    if (state == UiModel::SlotState::changed)
    {
        if (const auto error = model.useChangedFile(slot); error.isNotEmpty())
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Couldn't use the file", error);
    }
    else if (state == UiModel::SlotState::missing || state == UiModel::SlotState::failed)
    {
        model.reconnect(slot);
    }
    tickSlow();
}

void AmpCabPage::update(bool slow)
{
    const float gr = std::abs(model.getLowGlueReductionDb());
    glueMeter.setLevel(gr / 12.0f);
    const auto text = "GR " + juce::String(gr, 1) + " dB";
    if (glueLabel.getText() != text)
        glueLabel.setText(text, juce::dontSendNotification);
    if (!slow)
        return updateVoicing();
    captureSlot.update(model.getSlotInfo(UiModel::Slot::model));
    cabSlot.update(model.getSlotInfo(UiModel::Slot::ir));
    // Quality: A2 captures only (H9).
    const bool available = model.isQualityAvailable();
    if (auto* q = findControl(pid::quality); q != nullptr && q->isBound())
        q->setEnabled(available);
    const auto error = model.getQualityError();
    const juce::String note = error.isNotEmpty() ? error : available ? juce::String("Lite: lighter on the CPU") : juce::String("A2 captures only");
    if (qualityNote.getText() != note)
        qualityNote.setText(note, juce::dontSendNotification);
    qualityNote.setColour(juce::Label::textColourId, tokenColour(*this, error.isNotEmpty() ? Token::warning : Token::inkMuted));
    // Fizz is ignored while Auto.
    if (auto* f = findControl(pid::fizzFreq); f != nullptr && f->isBound())
        f->setEnabled(model.getValue(pid::fizzAuto) < 0.5f);
    const auto irState = model.getSlotInfo(UiModel::Slot::ir).state;
    irHeld = irState == UiModel::SlotState::loaded || irState == UiModel::SlotState::changed;
    updateVoicing();
}

// The voicing graph, engaged as the engine decides (SplitPath::setCabInPath): Fizz Auto is on at 5.5 kHz unless an
// enabled cab holds an IR; Manual is off at 20 kHz and above.
void AmpCabPage::updateVoicing()
{
    const bool fizzAuto = model.getValue(pid::fizzAuto) > 0.5f;
    const bool cabInPath = irHeld && model.getValue(pid::irEnabled) > 0.5f;
    const float fizzHz = model.getValue(pid::fizzFreq);
    const bool fizzOn = fizzAuto ? !cabInPath : fizzHz < pid::fizzOffHz;
    voicing.set(model.getValue(pid::grunt), model.getValue(pid::attack), fizzOn,
                fizzAuto ? engine::SplitPath::fizzAutoHz : (double) fizzHz);
}
} // namespace umbriel::ui
