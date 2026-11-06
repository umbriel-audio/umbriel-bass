// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "EqCurve.h"

#include "../../../dsp/BassEq.h"

namespace umbriel::ui::graphs
{
namespace
{
namespace pid = umbriel::params;
using Eq = umbriel::dsp::BassEq;
constexpr double lowHz = 20.0, highHz = 20000.0, rangeDb = 18.0;
constexpr std::array<double, 3> bassCorners { 40.0, 80.0, 100.0 };
const char* const shownIds[] { pid::eqOn,    pid::eqBass,       pid::eqBassFreq, pid::eqLowMid,     pid::eqLowMidFreq,
                               pid::eqLowMidQ, pid::eqHighMid, pid::eqHighMidFreq, pid::eqHighMidQ, pid::eqTreble };
} // namespace

// ==== F2 spectrum ====================================================================================================
EqSpectrumAnalyser::EqSpectrumAnalyser(std::vector<double> displayHz, double sampleRate)
    : frequencies(std::move(displayHz)), ring((size_t) fftSize, 0.0f), window((size_t) fftSize),
      magnitude((size_t) fftSize / 2 + 1, 0.0f), lowBin(frequencies.size()), highBin(frequencies.size()),
      levels(frequencies.size(), floorDb), buffer((size_t) fftSize), twiddles((size_t) fftSize / 2),
      bitReversed((size_t) fftSize)
{
    const double twoPi = juce::MathConstants<double>::twoPi;
    for (int i = 0; i < fftSize; ++i)
    {
        window[(size_t) i] = (float) (0.5 - 0.5 * std::cos(twoPi * i / fftSize));
        int reversed = 0;
        for (int b = 0; b < fftOrder; ++b)
            reversed |= ((i >> b) & 1) << (fftOrder - 1 - b);
        bitReversed[(size_t) i] = reversed;
    }
    for (int k = 0; k < fftSize / 2; ++k)
        twiddles[(size_t) k] = std::polar(1.0f, (float) (-twoPi * k / fftSize));
    const double binsPerHz = fftSize / (sampleRate > 0.0 ? sampleRate : 48000.0);
    const double halfBand = std::exp2(1.0 / 12.0); // +-1/12 octave: 1/6-octave smoothing
    for (size_t i = 0; i < frequencies.size(); ++i)
    {
        lowBin[i] = (float) (frequencies[i] / halfBand * binsPerHz);
        highBin[i] = (float) (frequencies[i] * halfBand * binsPerHz);
    }
}

void EqSpectrumAnalyser::push(const float* samples, int count) noexcept
{
    for (int i = 0; i < count; ++i)
    {
        const float s = samples[i];
        ring[(size_t) writeIndex] = std::isfinite(s) ? s : 0.0f;
        writeIndex = (writeIndex + 1) & (fftSize - 1);
    }
}

void EqSpectrumAnalyser::pushSilence(int count) noexcept
{
    for (int i = 0; i < juce::jmin(count, fftSize); ++i)
    {
        ring[(size_t) writeIndex] = 0.0f;
        writeIndex = (writeIndex + 1) & (fftSize - 1);
    }
}

void EqSpectrumAnalyser::reset() noexcept
{
    std::fill(ring.begin(), ring.end(), 0.0f);
    std::fill(levels.begin(), levels.end(), floorDb);
    writeIndex = 0;
}

void EqSpectrumAnalyser::analyse() noexcept
{
    // Oldest sample first, windowed, in bit-reversed order; then an in-place radix-2 FFT.
    for (int i = 0; i < fftSize; ++i)
        buffer[(size_t) bitReversed[(size_t) i]] = { ring[(size_t) ((writeIndex + i) & (fftSize - 1))] * window[(size_t) i], 0.0f };
    for (int length = 2; length <= fftSize; length <<= 1)
    {
        const int half = length / 2, stride = fftSize / length;
        for (int start = 0; start < fftSize; start += length)
            for (int j = 0; j < half; ++j)
            {
                auto& a = buffer[(size_t) (start + j)];
                auto& b = buffer[(size_t) (start + j + half)];
                const auto v = b * twiddles[(size_t) (j * stride)];
                b = a - v;
                a += v;
            }
    }
    const float scale = 4.0f / (float) fftSize; // a sine of amplitude A peaks at A * N / 4 through the Hann window
    for (size_t k = 0; k < magnitude.size(); ++k)
        magnitude[k] = std::abs(buffer[k]) * scale;

    const int lastBin = (int) magnitude.size() - 1;
    for (size_t i = 0; i < levels.size(); ++i)
    {
        const float lo = lowBin[i], hi = highBin[i];
        float amplitude = 0.0f;
        const int from = juce::jlimit(0, lastBin, (int) std::ceil(lo));
        const int to = juce::jlimit(0, lastBin, (int) std::floor(hi));
        if (to < from)
        {
            // No bin inside the band (the low end): interpolate between the two bins around its centre.
            const float centre = 0.5f * (lo + hi);
            const int i0 = juce::jlimit(0, lastBin, (int) std::floor(centre));
            const int i1 = juce::jmin(lastBin, i0 + 1);
            const float frac = juce::jlimit(0.0f, 1.0f, centre - (float) i0);
            amplitude = magnitude[(size_t) i0] + frac * (magnitude[(size_t) i1] - magnitude[(size_t) i0]);
        }
        else
        {
            for (int k = from; k <= to; ++k)
                amplitude = juce::jmax(amplitude, magnitude[(size_t) k]);
        }
        const float db = juce::jlimit(floorDb, ceilingDb, 20.0f * std::log10(amplitude + 1.0e-10f));
        levels[i] += (db > levels[i] ? attack : release) * (db - levels[i]);
    }
}

float EqSpectrumAnalyser::levelDbAt(double hz) const noexcept
{
    if (levels.empty())
        return floorDb;
    size_t best = 0;
    for (size_t i = 1; i < frequencies.size(); ++i)
        if (std::abs(std::log(frequencies[i] / hz)) < std::abs(std::log(frequencies[best] / hz)))
            best = i;
    return levels[best];
}

bool EqSpectrumAnalyser::isAtFloor() const noexcept
{
    for (const float level : levels)
        if (level > floorDb + 0.5f)
            return false;
    return true;
}

EqCurveEditor::~EqCurveEditor()
{
    stopTimer();
}

void EqCurveEditor::updateSpectrumRunning()
{
    if (isShowing())
    {
        if (!isTimerRunning())
        {
            resumeSpectrum();
            startTimer((1000 + maxFps - 1) / maxFps);
        }
    }
    else
    {
        stopTimer();
    }
}

void EqCurveEditor::resumeSpectrum()
{
    // While the curve was hidden the tap filled, and a full FIFO drops the newest samples: what waits is the audio from
    // just after the curve was hidden, possibly minutes old. Throw it away, and start the picture from the floor rather
    // than from the frame drawn before hiding, so the first frame shows only live audio.
    for (int i = 0; i < 2 * ::engine::SonarFifo::capacity / readChunk; ++i)
        if (model.readEqSpectrumTap(scratch.data(), readChunk) < readChunk)
            break;
    spectrum.reset();
    if (spectrumShown)
        repaint();
    spectrumShown = false;
    nextFrameMs = 0.0;
}

void EqCurveEditor::timerCallback()
{
    if (!isShowing()) // the page was hidden: no analysis until it shows again
    {
        stopTimer();
        return;
    }
    advanceSpectrum(juce::Time::getMillisecondCounterHiRes());
}

bool EqCurveEditor::advanceSpectrum(double nowMs)
{
    constexpr double interval = 1000.0 / maxFps, slackMs = 1.0;
    if (nowMs < nextFrameMs - slackMs)
        return false;
    // Keep the cadence (at most maxFps over any stretch); after a stall, start a fresh one instead of catching up.
    nextFrameMs = nowMs < nextFrameMs + interval ? nextFrameMs + interval : nowMs + interval;

    // Drain what arrived since the last frame (the backlog from a hidden spell was thrown away when the timer started);
    // the analyser keeps the newest fftSize of these samples. The engine pushes every block, silent or not, so a chunk
    // below silenceFloor goes in as exact zeros and counts as silence.
    int total = 0;
    bool heard = false;
    for (int i = 0; i < 16; ++i)
    {
        const int n = juce::jmin(model.readEqSpectrumTap(scratch.data(), readChunk), readChunk);
        if (n <= 0)
            break;
        float peak = 0.0f;
        for (int k = 0; k < n; ++k)
            peak = juce::jmax(peak, std::abs(scratch[(size_t) k]));
        if (peak >= silenceFloor)
        {
            spectrum.push(scratch.data(), n);
            heard = true;
        }
        else
        {
            spectrum.pushSilence(n);
        }
        total += n;
        if (n < readChunk)
            break;
    }
    if (!heard && !spectrumShown)
        return true; // silent and nothing drawn: idle, no analysis, no repaint
    if (total == 0) // no audio flowing: let the picture fall instead of repeating the last window
        spectrum.pushSilence((int) (UiModel::eqSpectrumSampleRate / maxFps));
    spectrum.analyse();
    ++spectrumFrames;
    const bool wasShown = spectrumShown;
    spectrumShown = !spectrum.isAtFloor();
    if (wasShown || spectrumShown) // a picture at the floor both frames draws nothing new
    {
        ++spectrumRepaints;
        repaint();
    }
    return true;
}

void EqCurveEditor::paintSpectrum(juce::Graphics& g, juce::Rectangle<float> plot)
{
    if (!spectrumShown)
        return;
    // Its own scale (floorDb at the bottom, 0 dBFS at the top), faint, under the grid's curve and points.
    const auto& levels = spectrum.getLevelsDb();
    const float range = EqSpectrumAnalyser::ceilingDb - EqSpectrumAnalyser::floorDb;
    juce::Path fill;
    fill.startNewSubPath(xForHz(frequencies.front()), plot.getBottom());
    for (size_t i = 0; i < levels.size(); ++i)
    {
        const float t = (levels[i] - EqSpectrumAnalyser::floorDb) / range;
        fill.lineTo(xForHz(frequencies[i]), plot.getBottom() - plot.getHeight() * juce::jlimit(0.0f, 1.0f, t));
    }
    fill.lineTo(xForHz(frequencies.back()), plot.getBottom());
    fill.closeSubPath();
    const auto colour = tokenColour(*this, Token::inkMuted);
    g.setColour(colour.withAlpha(0.12f));
    g.fillPath(fill);
    g.setColour(colour.withAlpha(0.28f));
    g.strokePath(fill, juce::PathStrokeType(1.0f));
}
// ==== end F2 spectrum ================================================================================================

EqCurveEditor::EqCurveEditor(UiModel& m)
    : model(m),
      points { { { pid::eqBass, pid::eqBassFreq, "Bass" },
                 { pid::eqLowMid, pid::eqLowMidFreq, "Low-mid" },
                 { pid::eqHighMid, pid::eqHighMidFreq, "High-mid" },
                 { pid::eqTreble, nullptr, "Treble" } } },
      frequencies(Eq::curveFrequencies(240, lowHz, highHz)),
      spectrum(frequencies, UiModel::eqSpectrumSampleRate),
      scratch((size_t) readChunk, 0.0f)
{
    setTitle("EQ curve");
    setDescription("Drag a numbered point: up and down for its gain, left and right for its frequency. Keys: 1 to 4 pick "
                   "a point, arrows nudge it.");
    setWantsKeyboardFocus(true);
    refresh();
}

juce::Rectangle<float> EqCurveEditor::plotArea() const
{
    return getLocalBounds().toFloat().reduced(16.0f, 0.0f).withTrimmedTop(44.0f).withTrimmedBottom(28.0f).withTrimmedLeft(30.0f);
}

float EqCurveEditor::xForHz(double hz) const
{
    const auto p = plotArea();
    return p.getX() + p.getWidth() * (float) (std::log(hz / lowHz) / std::log(highHz / lowHz));
}

double EqCurveEditor::hzForX(float x) const
{
    const auto p = plotArea();
    const double t = juce::jlimit(0.0, 1.0, (double) (x - p.getX()) / (double) juce::jmax(1.0f, p.getWidth()));
    return lowHz * std::pow(highHz / lowHz, t);
}

float EqCurveEditor::yForDb(double db) const
{
    const auto p = plotArea();
    return p.getCentreY() - p.getHeight() * 0.5f * (float) (db / rangeDb);
}

double EqCurveEditor::dbForY(float y) const
{
    const auto p = plotArea();
    return -(double) (y - p.getCentreY()) / (double) juce::jmax(1.0f, p.getHeight() * 0.5f) * rangeDb;
}

double EqCurveEditor::pointHz(int index) const
{
    switch (index)
    {
        case 0: return bassCorners[(size_t) juce::jlimit(0, 2, juce::roundToInt(model.getValue(pid::eqBassFreq)))];
        case 1: return model.getValue(pid::eqLowMidFreq);
        case 2: return model.getValue(pid::eqHighMidFreq);
        default: return Eq::trebleHz;
    }
}

juce::Point<float> EqCurveEditor::getPointPosition(int index) const
{
    return { xForHz(pointHz(index)), yForDb(model.getValue(points[(size_t) index].gainId)) };
}

void EqCurveEditor::selectPoint(int index)
{
    selected = juce::jlimit(0, numPoints - 1, index);
    repaint();
}

void EqCurveEditor::refresh()
{
    updateSpectrumRunning(); // F2: the page's tick finds the curve showing again (or hidden)
    bool changed = false;
    for (size_t i = 0; i < shown.size(); ++i)
    {
        const float v = model.getValue(shownIds[i]);
        if (v != shown[i])
        {
            shown[i] = v;
            changed = true;
        }
    }
    if (changed)
        repaint();
}

void EqCurveEditor::writeFrequency(int index, double hz)
{
    const auto* id = points[(size_t) index].freqId;
    if (id == nullptr)
        return;
    if (index == 0) // the Bass corner is a choice: the nearest of 40/80/100 Hz (in octaves)
    {
        int best = 0;
        for (int i = 1; i < 3; ++i)
            if (std::abs(std::log(hz / bassCorners[(size_t) i])) < std::abs(std::log(hz / bassCorners[(size_t) best])))
                best = i;
        model.setValueInGesture(id, (float) best);
        return;
    }
    model.setValueInGesture(id, (float) hz);
}

void EqCurveEditor::mouseDown(const juce::MouseEvent& e)
{
    dragging = -1;
    float nearest = 18.0f;
    for (int i = 0; i < numPoints; ++i)
        if (const float d = getPointPosition(i).getDistanceFrom(e.position); d < nearest)
        {
            nearest = d;
            dragging = i;
        }
    if (dragging < 0 || !model.hasParameter(points[(size_t) dragging].gainId))
    {
        dragging = -1;
        return;
    }
    selectPoint(dragging);
    model.beginGesture(points[(size_t) dragging].gainId);
    if (const auto* id = points[(size_t) dragging].freqId)
        model.beginGesture(id);
}

void EqCurveEditor::mouseDrag(const juce::MouseEvent& e)
{
    if (dragging < 0)
        return;
    const auto& point = points[(size_t) dragging];
    model.setValueInGesture(point.gainId, (float) juce::jlimit(Eq::minGainDb, Eq::maxGainDb, dbForY(e.position.y)));
    writeFrequency(dragging, hzForX(e.position.x));
    refresh();
}

void EqCurveEditor::mouseUp(const juce::MouseEvent&)
{
    if (dragging < 0)
        return;
    const auto& point = points[(size_t) dragging];
    model.endGesture(point.gainId);
    if (point.freqId != nullptr)
        model.endGesture(point.freqId);
    dragging = -1;
}

void EqCurveEditor::nudge(int index, double gainStep, int freqDirection)
{
    const auto& point = points[(size_t) index];
    if (gainStep != 0.0 && model.hasParameter(point.gainId))
    {
        model.beginGesture(point.gainId);
        model.setValueInGesture(point.gainId, (float) juce::jlimit(Eq::minGainDb, Eq::maxGainDb,
                                                                   (double) model.getValue(point.gainId) + gainStep));
        model.endGesture(point.gainId);
    }
    if (freqDirection != 0 && point.freqId != nullptr && model.hasParameter(point.freqId))
    {
        model.beginGesture(point.freqId);
        if (index == 0)
            model.setValueInGesture(point.freqId, (float) juce::jlimit(0, 2, juce::roundToInt(model.getValue(point.freqId)) + freqDirection));
        else
            model.setValueInGesture(point.freqId, (float) (pointHz(index) * std::pow(2.0, freqDirection / 12.0)));
        model.endGesture(point.freqId);
    }
    refresh();
}

bool EqCurveEditor::keyPressed(const juce::KeyPress& key)
{
    const int c = key.getTextCharacter() != 0 ? (int) key.getTextCharacter() : key.getKeyCode();
    if (c >= '1' && c <= '4' && !key.getModifiers().isAnyModifierKeyDown())
    {
        selectPoint(c - '1');
        return true;
    }
    const double step = key.getModifiers().isShiftDown() ? 0.1 : 0.5;
    if (key.getKeyCode() == juce::KeyPress::upKey)
        nudge(selected, step, 0);
    else if (key.getKeyCode() == juce::KeyPress::downKey)
        nudge(selected, -step, 0);
    else if (key.getKeyCode() == juce::KeyPress::rightKey)
        nudge(selected, 0.0, 1);
    else if (key.getKeyCode() == juce::KeyPress::leftKey)
        nudge(selected, 0.0, -1);
    else
        return false;
    return true;
}

std::unique_ptr<juce::AccessibilityHandler> EqCurveEditor::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::group);
}

void EqCurveEditor::paint(juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();
    g.setColour(tokenColour(*this, Token::surfaceSunken));
    g.fillRoundedRectangle(area, cornerRadius);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawRoundedRectangle(area.reduced(0.5f), cornerRadius, 1.0f);
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    g.setColour(tokenColour(*this, Token::ink));
    g.drawText("CURVE", area.reduced(16.0f, 0.0f).removeFromTop(36.0f), juce::Justification::centredLeft);
    g.setFont(juce::FontOptions(13.0f));
    g.setColour(tokenColour(*this, Token::inkMuted));
    g.drawText("drag a point; 1-4 and the arrows on the keyboard", area.reduced(16.0f, 0.0f).removeFromTop(36.0f).withTrimmedLeft(70.0f),
               juce::Justification::centredLeft);

    const auto plot = plotArea();
    for (double db : { 12.0, 6.0, 0.0, -6.0, -12.0 })
    {
        g.setColour(tokenColour(*this, Token::outline).withAlpha(db == 0.0 ? 1.0f : 0.5f));
        g.drawHorizontalLine(juce::roundToInt(yForDb(db)), plot.getX(), plot.getRight());
        g.setColour(tokenColour(*this, Token::inkMuted));
        g.drawText((db > 0 ? "+" : "") + juce::String(juce::roundToInt(db)),
                   juce::Rectangle<float>(plot.getX() - 36.0f, yForDb(db) - 9.0f, 32.0f, 18.0f), juce::Justification::centredRight);
    }
    for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
    {
        g.setColour(tokenColour(*this, Token::outline).withAlpha(0.5f));
        g.drawVerticalLine(juce::roundToInt(xForHz(hz)), plot.getY(), plot.getBottom());
        g.setColour(tokenColour(*this, Token::inkMuted));
        g.drawText(hz >= 1000.0 ? juce::String(juce::roundToInt(hz / 1000.0)) + "k" : juce::String(juce::roundToInt(hz)),
                   juce::Rectangle<float>(xForHz(hz) - 20.0f, plot.getBottom() + 4.0f, 40.0f, 18.0f), juce::Justification::centred);
    }
    // F2: the live spectrum, faint, under the curve and the points, labelled with where it is tapped.
    paintSpectrum(g, plot);
    if (spectrumShown)
    {
        g.setFont(juce::FontOptions(11.0f));
        g.setColour(tokenColour(*this, Token::inkMuted));
        g.drawText(spectrumLabel, plot.withHeight(16.0f).reduced(6.0f, 0.0f), juce::Justification::centredRight);
    }

    Eq::Settings s;
    s.enabled = model.getValue(pid::eqOn) > 0.5f;
    s.bassCorner = (Eq::BassCorner) juce::jlimit(0, 2, juce::roundToInt(model.getValue(pid::eqBassFreq)));
    s.bassDb = model.getValue(pid::eqBass);
    s.lowMidDb = model.getValue(pid::eqLowMid);
    s.lowMidHz = model.getValue(pid::eqLowMidFreq);
    s.lowMidQ = model.getValue(pid::eqLowMidQ);
    s.highMidDb = model.getValue(pid::eqHighMid);
    s.highMidHz = model.getValue(pid::eqHighMidFreq);
    s.highMidQ = model.getValue(pid::eqHighMidQ);
    s.trebleDb = model.getValue(pid::eqTreble);
    std::vector<double> db(frequencies.size());
    Eq::magnitudeResponseDb(s, 48000.0, frequencies.data(), db.data(), (int) db.size());
    juce::Path curve;
    for (size_t i = 0; i < db.size(); ++i)
    {
        const juce::Point<float> pt { xForHz(frequencies[i]), juce::jlimit(plot.getY(), plot.getBottom(), yForDb(db[i])) };
        if (i == 0)
            curve.startNewSubPath(pt);
        else
            curve.lineTo(pt);
    }
    g.setColour(tokenColour(*this, s.enabled ? Token::accent : Token::inkMuted));
    g.strokePath(curve, juce::PathStrokeType(2.2f));

    for (int i = 0; i < numPoints; ++i)
    {
        const auto pt = getPointPosition(i);
        const bool isSelected = i == selected;
        g.setColour(tokenColour(*this, isSelected ? Token::accentStrong : Token::surfaceRaised));
        g.fillEllipse(pt.x - 10.0f, pt.y - 10.0f, 20.0f, 20.0f);
        g.setColour(tokenColour(*this, Token::accent));
        g.drawEllipse(pt.x - 10.0f, pt.y - 10.0f, 20.0f, 20.0f, 1.4f);
        g.setColour(tokenColour(*this, isSelected ? Token::surface : Token::ink));
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText(juce::String(i + 1), juce::Rectangle<float>(pt.x - 10.0f, pt.y - 10.0f, 20.0f, 20.0f), juce::Justification::centred);
    }
    if (hasKeyboardFocus(false))
    {
        g.setColour(tokenColour(*this, Token::accentStrong));
        g.drawRoundedRectangle(area.reduced(1.5f), cornerRadius, 2.0f);
    }
}
} // namespace umbriel::ui::graphs
