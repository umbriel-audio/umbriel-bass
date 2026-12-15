// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Pages.h"

namespace umbriel::ui
{
namespace
{
constexpr int sideMargin = 32, gap = 10, sectionTitleHeight = 18, moreRowHeight = 44;
juce::String dot() { return juce::String(juce::CharPointer_UTF8(" \xc2\xb7 ")); }

juce::Font titleFont() { return juce::Font(juce::FontOptions(22.0f, juce::Font::bold)); }
} // namespace

// ---- ChoiceKeys --------------------------------------------------------------------------------------------------
ChoiceKeys::Key::Key(ChoiceKeys& o, int i) : owner(o), index(i)
{
    setClickingTogglesState(false);
    setToggleable(true); // screen readers hear the selected item as checked
    style::setKeyKind(*this, style::KeyKind::key);
    onClick = [this]
    {
        auto& combo = owner.control.getCombo();
        if (owner.control.isBound() && combo.getSelectedItemIndex() != index)
            combo.setSelectedItemIndex(index, juce::sendNotificationSync); // its attachment: one host gesture
        owner.refresh();
    };
}

void ChoiceKeys::Key::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const auto* theme = themeOf(*this);
    if (!owner.drawShape || theme == nullptr)
        return juce::TextButton::paintButton(g, highlighted, down);
    // A key with a shape: its name on the top line and the shape under it, never through it.
    getLookAndFeel().drawButtonBackground(g, *this, findColour(juce::TextButton::buttonColourId), highlighted, down);
    auto area = getLocalBounds().toFloat().reduced(10.0f, 4.0f);
    const auto shape = area.removeFromBottom(16.0f);
    theme->drawKeyText(g, area, getButtonText(), style::KeyKind::key, getToggleState(), highlighted, isEnabled());
    owner.drawShape(g, index, shape.withTrimmedBottom(3.0f), getToggleState());
}

ChoiceKeys::ChoiceKeys(BoundControl& c, const juce::String& cap, int w, int h)
    : control(c), caption(cap), keyWidth(w), keyHeight(h)
{
    addChildComponent(control); // the parameter's one bound control, hidden: the keys speak for it
    control.setVisible(false);
    juce::StringArray names;
    if (control.isBound())
        for (int i = 0; i < control.getCombo().getNumItems(); ++i)
            names.add(control.getCombo().getItemText(i));
    else if (const auto* spec = umbriel::params::find(control.getParameterId()))
        names = umbriel::params::choiceNames(*spec);
    for (int i = 0; i < names.size(); ++i)
    {
        auto* key = keys.add(new Key(*this, i));
        key->setButtonText(names[i]);
        key->setTitle(control.getTitle() + ": " + names[i]);
        key->setWantsKeyboardFocus(true);
        key->setEnabled(control.isBound());
        addAndMakeVisible(key);
    }
    setTitle(control.getTitle());
    refresh();
}

void ChoiceKeys::refresh()
{
    const int index = control.isBound() ? control.getCombo().getSelectedItemIndex() : -1;
    if (index == selectedIndex)
        return;
    selectedIndex = index;
    for (int i = 0; i < keys.size(); ++i)
        keys[i]->setToggleState(i == index, juce::dontSendNotification);
    repaint();
}

int ChoiceKeys::preferredWidth() const
{
    return juce::jmax(80, keys.size() * keyWidth + juce::jmax(0, keys.size() - 1) * 6);
}

void ChoiceKeys::paint(juce::Graphics& g)
{
    g.setColour(tokenColour(*this, Token::inkMuted));
    g.setFont(juce::FontOptions(13.0f));
    g.drawText(caption, getLocalBounds().removeFromTop(18), juce::Justification::centredLeft);
}

void ChoiceKeys::resized()
{
    auto area = getLocalBounds().withTrimmedTop(22);
    for (auto* key : keys)
    {
        key->setBounds(area.removeFromLeft(keyWidth).withHeight(keyHeight));
        area.removeFromLeft(6);
    }
}

// ---- HoldKey -----------------------------------------------------------------------------------------------------
HoldKey::HoldKey(const juce::String& text) : juce::TextButton(text)
{
    setClickingTogglesState(false);
    setWantsKeyboardFocus(true);
    style::setKeyKind(*this, style::KeyKind::latch);
}

HoldKey::~HoldKey() { setHeld(false); }

void HoldKey::setHeld(bool on)
{
    if (on && !isEnabled())
        return;
    if (held == on)
        return;
    held = on;
    setToggleState(on, juce::dontSendNotification);
    if (onHoldChanged)
        onHoldChanged(on);
}

void HoldKey::mouseDown(const juce::MouseEvent& e)
{
    juce::TextButton::mouseDown(e);
    if (e.mods.isLeftButtonDown())
        setHeld(true);
}

void HoldKey::mouseUp(const juce::MouseEvent& e)
{
    juce::TextButton::mouseUp(e);
    setHeld(false);
}

bool HoldKey::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::spaceKey || key == juce::KeyPress::returnKey)
    {
        setHeld(true);
        return true;
    }
    return juce::TextButton::keyPressed(key);
}

bool HoldKey::keyStateChanged(bool isKeyDown)
{
    if (held && !isKeyDown && !juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::spaceKey)
        && !juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::returnKey) && !isMouseButtonDown())
        setHeld(false);
    return juce::TextButton::keyStateChanged(isKeyDown);
}

void HoldKey::focusLost(FocusChangeType type)
{
    setHeld(false);
    juce::TextButton::focusLost(type);
}

void HoldKey::visibilityChanged()
{
    if (!isVisible())
        setHeld(false);
    juce::TextButton::visibilityChanged();
}

void HoldKey::parentHierarchyChanged()
{
    if (getParentComponent() == nullptr)
        setHeld(false);
    juce::TextButton::parentHierarchyChanged();
}

// ---- StationPage -------------------------------------------------------------------------------------------------
StationPage::StationPage(UiModel& m, Station s, const juce::String& sub) : model(m), station(s), subtitle(sub)
{
    setTitle(stationName(s) + " page");
    moreButton.setTooltip("More " + stationName(s) + " settings. A dot means one of them is changed.");
    moreButton.setClickingTogglesState(false);
    moreButton.onClick = [this] { setMoreOpen(!moreOpen); };
    style::setKeyKind(moreButton, style::KeyKind::key);
    summary.setFont(juce::FontOptions(13.0f));
    summary.setJustificationType(juce::Justification::centredLeft);
    summary.setMinimumHorizontalScale(1.0f);
    addChildComponent(moreButton);
    addChildComponent(summary);
    addChildComponent(moreFold);
    moreFold.setTitle("More " + stationName(s));
}

StationPage::~StationPage()
{
    stopTimer();
    unwatchAncestors();
}

std::vector<BoundControl*> StationPage::getControls() const
{
    std::vector<BoundControl*> result;
    for (const auto& c : controls)
        result.push_back(c.get());
    return result;
}

BoundControl* StationPage::findControl(const juce::String& id) const
{
    for (const auto& c : controls)
        if (c->getParameterId() == id)
            return c.get();
    return nullptr;
}

BoundControl& StationPage::bind(const char* id, const juce::String& label, style::KnobSize size,
                                BoundControl::Shape placeholderShape)
{
    controls.push_back(std::make_unique<BoundControl>(model, id, label, placeholderShape));
    auto& c = *controls.back();
    style::setKnobSize(c.getSlider(), size);
    style::setKeyKind(c.getToggle(), style::KeyKind::latch);
    addAndMakeVisible(c);
    return c;
}

ChoiceKeys& StationPage::keys(const char* id, const juce::String& caption, int keyWidth, int keyHeight)
{
    auto& control = bind(id, caption, style::KnobSize::medium, BoundControl::Shape::choice);
    auto& k = make<ChoiceKeys>(control, caption, keyWidth, keyHeight);
    addAndMakeVisible(k);
    choiceKeys.push_back(&k);
    return k;
}

StationPage::Item StationPage::item(BoundControl& c) const
{
    switch (c.getShape())
    {
        case BoundControl::Shape::toggle: return { &c, 76, 58 };
        case BoundControl::Shape::choice: return { &c, 132, 58 };
        case BoundControl::Shape::knob: break;
    }
    switch (style::getKnobSize(c.getSlider()))
    {
        case style::KnobSize::large: return { &c, 112, 128 };
        case style::KnobSize::small: return { &c, 78, 88 };
        case style::KnobSize::medium: break;
    }
    return { &c, 90, 104 };
}

juce::Label& StationPage::note(const juce::String& text, int fontSize)
{
    auto& l = make<juce::Label>();
    l.setText(text, juce::dontSendNotification);
    l.setFont(juce::FontOptions((float) fontSize));
    l.setJustificationType(juce::Justification::topLeft);
    l.setMinimumHorizontalScale(1.0f);
    l.setColour(juce::Label::textColourId, tokenColour(*this, Token::inkMuted));
    addAndMakeVisible(l);
    return l;
}

void StationPage::setHead(const char* onId)
{
    head = &bind(onId, {}); // N3 shows just the latch: no caption above it (its title still names the parameter)
}

void StationPage::addSection(const juce::String& title, std::vector<Item> items, Token titleToken)
{
    for (auto& i : items)
        if (i.component->getParentComponent() != this)
            addAndMakeVisible(*i.component);
    sections.push_back({ title, std::move(items), titleToken });
}

void StationPage::addMore(std::initializer_list<std::tuple<const char*, const char*, BoundControl::Shape>> items,
                          juce::StringArray summary_)
{
    for (const auto& [id, label, shape] : items)
    {
        auto& c = bind(id, label, style::KnobSize::small, shape);
        moreFold.addAndMakeVisible(c);
        moreItems.push_back(item(c));
        moreIds.add(id);
        moreLabels.add(label);
    }
    summaryIds = std::move(summary_);
    moreButton.setVisible(true);
    summary.setVisible(summaryIds.size() > 0);
}

void StationPage::setGraph(juce::Component& g)
{
    graph = &g;
    addAndMakeVisible(g);
}

void StationPage::setSubtitle(const juce::String& text)
{
    if (text == subtitle)
        return;
    subtitle = text;
    repaint();
}

void StationPage::setMoreOpen(bool open)
{
    if (moreIds.isEmpty())
        open = false;
    moreOpen = open;
    moreButton.setToggleState(open, juce::dontSendNotification);
    moreFold.setVisible(open);
    if (graph != nullptr)
        graph->setVisible(!open);
    repaint();
}

juce::String StationPage::buildSummary() const
{
    juce::StringArray parts;
    for (const auto& id : summaryIds)
    {
        auto* p = model.findParameter(id);
        const int index = moreIds.indexOf(id);
        if (p == nullptr || index < 0)
            continue;
        const auto unit = p->getLabel();
        parts.add(moreLabels[index] + " " + p->getCurrentValueAsText() + (unit.isNotEmpty() ? " " + unit : ""));
    }
    // Two lines, split in the middle.
    const int half = (parts.size() + 1) / 2;
    juce::StringArray first, second;
    for (int i = 0; i < parts.size(); ++i)
        (i < half ? first : second).add(parts[i]);
    return first.joinIntoString(dot()) + (second.isEmpty() ? juce::String() : "\n" + second.joinIntoString(dot()));
}

void StationPage::tick()
{
    // JUCE sends no hierarchy change when the window is taken off screen (removeFromDesktop): the next tick notices.
    if (isTimerRunning() && !isPageShown())
        return updateShown();
    const bool slow = (tickCount++ % 8) == 0;
    for (auto* k : choiceKeys)
        k->refresh();
    update(false);
    if (slow)
        tickSlow();
}

void StationPage::tickSlow()
{
    update(true);
    if (!moreIds.isEmpty())
    {
        const auto text = drawerButtonText(model, "MORE", moreIds);
        if (moreButton.getButtonText() != text)
            moreButton.setButtonText(text);
        if (summaryIds.size() > 0)
            if (const auto s = buildSummary(); s != summary.getText())
                summary.setText(s, juce::dontSendNotification);
    }
}

bool StationPage::isPageShown() const
{
    for (const juce::Component* c = this; c != nullptr; c = c->getParentComponent())
        if (!c->isVisible())
            return false;
    // On screen: the top-level component has a window (a plugin editor gets one from the host). A page, or a wrapper
    // holding it, that is detached from the editor has none, so it doesn't tick.
    return getTopLevelComponent()->getPeer() != nullptr;
}

void StationPage::updateShown()
{
    if (isPageShown())
    {
        if (!isTimerRunning())
        {
            tickSlow();
            startTimerHz(tickHz);
        }
        return;
    }
    stopTimer();
    pageHidden();
}

void StationPage::watchAncestors()
{
    unwatchAncestors();
    for (auto* p = getParentComponent(); p != nullptr; p = p->getParentComponent())
    {
        p->addComponentListener(this);
        watched.add(p);
    }
}

void StationPage::unwatchAncestors()
{
    for (auto& p : watched)
        if (p != nullptr)
            p->removeComponentListener(this);
    watched.clear();
}

void StationPage::visibilityChanged() { updateShown(); }

// Called when this page or any ancestor gains or loses a parent or a window (JUCE tells the whole subtree).
void StationPage::parentHierarchyChanged()
{
    watchAncestors();
    updateShown();
}

void StationPage::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().reduced(sideMargin, 0);
    auto headArea = bounds.withHeight(headHeight);
    g.setFont(titleFont());
    g.setColour(tokenColour(*this, Token::ink));
    const auto title = stationName(station).toUpperCase();
    const int titleWidth = (int) juce::GlyphArrangement::getStringWidth(titleFont(), title) + 16;
    g.drawText(title, headArea.removeFromLeft(titleWidth), juce::Justification::centredLeft);
    if (head != nullptr)
        headArea.removeFromLeft(72);
    g.setFont(juce::FontOptions(14.0f));
    g.setColour(tokenColour(*this, Token::inkMuted));
    g.drawText(subtitle, headArea, juce::Justification::centredLeft);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawHorizontalLine(headHeight - 1, (float) bounds.getX(), (float) bounds.getRight());

    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    for (const auto& s : sections)
        if (!s.items.empty() && s.title.isNotEmpty())
        {
            g.setColour(tokenColour(*this, s.titleToken));
            const auto first = s.items.front().component->getBounds();
            g.drawText(s.title.toUpperCase(), juce::Rectangle<int>(first.getX(), first.getY() - sectionTitleHeight, 300, sectionTitleHeight - 2),
                       juce::Justification::centredLeft);
        }
    if (moreOpen)
    {
        const auto r = moreFold.getBounds().toFloat();
        g.setColour(tokenColour(*this, Token::surfaceSunken));
        g.fillRoundedRectangle(r, cornerRadius);
        g.setColour(tokenColour(*this, Token::outline));
        g.drawRoundedRectangle(r.reduced(0.5f), cornerRadius, 1.0f);
    }
}

void StationPage::resized()
{
    auto area = getLocalBounds().reduced(sideMargin, 0).withTrimmedBottom(14);
    auto headArea = area.removeFromTop(headHeight);
    if (head != nullptr)
    {
        const int titleWidth = (int) juce::GlyphArrangement::getStringWidth(titleFont(), stationName(station).toUpperCase()) + 16;
        // A BoundControl keeps 18 px above its latch for a caption (empty here) and centres the latch below that, at
        // 8 + height / 2: placed so the latch sits on the title's centre line.
        constexpr int headControlHeight = 40;
        head->setBounds(headArea.getX() + titleWidth, headArea.getCentreY() - 8 - headControlHeight / 2, 64,
                        headControlHeight);
    }
    area.removeFromTop(8);
    auto left = area.removeFromLeft(juce::jmin(leftWidth, area.getWidth()));
    area.removeFromLeft(32);
    area = layoutRightColumn(area);
    if (graph != nullptr)
        graph->setBounds(area);
    moreFold.setBounds(area);

    if (!moreIds.isEmpty())
    {
        auto row = left.removeFromBottom(moreRowHeight).withTrimmedTop(8);
        moreButton.setBounds(row.removeFromLeft(96).withSizeKeepingCentre(96, 30));
        row.removeFromLeft(14);
        summary.setBounds(row);
    }

    // Sections flow left to right, wrapping into rows.
    int x = left.getX(), y = left.getY() + sectionTitleHeight, rowHeight = 0;
    for (auto& s : sections)
    {
        int width = 0, height = 0;
        for (const auto& i : s.items)
        {
            width += i.width + (width > 0 ? gap : 0);
            height = juce::jmax(height, i.height);
        }
        if (x > left.getX() && x + width > left.getRight())
        {
            x = left.getX();
            y += rowHeight + sectionTitleHeight + 6;
            rowHeight = 0;
        }
        int ix = x;
        for (const auto& i : s.items)
        {
            i.component->setBounds(ix, y, i.width, i.height);
            ix += i.width + gap;
        }
        x += width + 24;
        rowHeight = juce::jmax(rowHeight, height);
    }

    // The fold: header buttons at the top right, the controls in a grid.
    auto fold = moreFold.getLocalBounds().reduced(16, 12);
    if (!moreHeaderButtons.empty())
    {
        auto top = fold.removeFromTop(30);
        for (auto* b : moreHeaderButtons)
        {
            b->setBounds(top.removeFromRight(140));
            top.removeFromRight(8);
        }
        fold.removeFromTop(8);
    }
    int fx = fold.getX(), fy = fold.getY(), foldRow = 0;
    for (const auto& i : moreItems)
    {
        if (fx > fold.getX() && fx + i.width > fold.getRight())
        {
            fx = fold.getX();
            fy += foldRow + 8;
            foldRow = 0;
        }
        i.component->setBounds(fx, fy, i.width, i.height);
        fx += i.width + gap;
        foldRow = juce::jmax(foldRow, i.height);
    }
}

// ---- The factory -------------------------------------------------------------------------------------------------
namespace
{
std::unique_ptr<StationPage> makeStationPage(Station station, UiModel& model)
{
    switch (station)
    {
        case Station::input: return std::make_unique<InputPage>(model);
        case Station::comp: return std::make_unique<CompPage>(model);
        case Station::envFilter: return std::make_unique<EnvFilterPage>(model);
        case Station::split: return std::make_unique<SplitPage>(model);
        case Station::ampCab: return std::make_unique<AmpCabPage>(model);
        case Station::eq: return std::make_unique<EqPage>(model);
        case Station::translate: return std::make_unique<TranslatePage>(model);
        case Station::output: return std::make_unique<OutputPage>(model);
    }
    return nullptr;
}
} // namespace

std::unique_ptr<juce::Component> createStationPage(Station station, UiModel& model)
{
    auto page = makeStationPage(station, model);
    if (page != nullptr)
        page->setSize(StationPage::baseWidth, StationPage::baseHeight); // lays it out at the base editor size
    return page;
}
} // namespace umbriel::ui
