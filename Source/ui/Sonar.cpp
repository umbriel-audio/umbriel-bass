// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Sonar.h"

#include <cmath>

namespace umbriel::ui
{
// ---- FrequencyAxis -------------------------------------------------------------------------------------------
float FrequencyAxis::xAt(double hz) const noexcept
{
    const double safe = hz > 0.0 ? hz : lowHz;
    return left + width * (float) (std::log(safe / lowHz) / std::log(highHz / lowHz));
}

double FrequencyAxis::hzAt(float x) const noexcept
{
    const double t = width > 0.0f ? (double) (x - left) / (double) width : 0.0;
    return lowHz * std::pow(highHz / lowHz, t);
}

// ---- SonarAnalyser -------------------------------------------------------------------------------------------
SonarAnalyser::SonarAnalyser()
    : ring((size_t) fftSize, 0.0f), window((size_t) fftSize), magnitude((size_t) fftSize / 2 + 1, 0.0f),
      buffer((size_t) fftSize), twiddles((size_t) fftSize / 2), bitReversed((size_t) fftSize)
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
}

void SonarAnalyser::setColumns(int columns, double rate)
{
    sampleRate = rate > 0.0 ? rate : 48000.0;
    columns = juce::jmax(0, columns);
    levels.assign((size_t) columns, 0.0f);
    columnLowBin.resize((size_t) columns);
    columnHighBin.resize((size_t) columns);
    const FrequencyAxis axis { 0.0f, (float) columns };
    const double binsPerHz = fftSize / sampleRate;
    for (int c = 0; c < columns; ++c)
    {
        columnLowBin[(size_t) c] = (float) (axis.hzAt((float) c) * binsPerHz);
        columnHighBin[(size_t) c] = (float) (axis.hzAt((float) c + 1.0f) * binsPerHz);
    }
}

void SonarAnalyser::push(const float* samples, int count) noexcept
{
    for (int i = 0; i < count; ++i)
    {
        const float s = samples[i];
        ring[(size_t) writeIndex] = std::isfinite(s) ? s : 0.0f;
        writeIndex = (writeIndex + 1) & (fftSize - 1);
    }
}

void SonarAnalyser::pushSilence(int count) noexcept
{
    for (int i = 0; i < juce::jmin(count, fftSize); ++i)
    {
        ring[(size_t) writeIndex] = 0.0f;
        writeIndex = (writeIndex + 1) & (fftSize - 1);
    }
}

void SonarAnalyser::analyse() noexcept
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
    // A sine of amplitude A peaks at A * N / 4 through the Hann window.
    const float scale = 4.0f / (float) fftSize;
    for (size_t k = 0; k < magnitude.size(); ++k)
        magnitude[k] = std::abs(buffer[k]) * scale;

    const int lastBin = (int) magnitude.size() - 1;
    for (size_t c = 0; c < levels.size(); ++c)
    {
        const float lo = columnLowBin[c], hi = columnHighBin[c];
        float amplitude = 0.0f;
        if (hi - lo < 1.0f)
        {
            // Narrower than a bin (the low end): interpolate between the two bins around the column's centre.
            const float centre = 0.5f * (lo + hi);
            const int i0 = juce::jlimit(0, lastBin, (int) std::floor(centre));
            const int i1 = juce::jmin(lastBin, i0 + 1);
            const float frac = juce::jlimit(0.0f, 1.0f, centre - (float) i0);
            amplitude = magnitude[(size_t) i0] + frac * (magnitude[(size_t) i1] - magnitude[(size_t) i0]);
        }
        else
        {
            const int from = juce::jlimit(0, lastBin, (int) std::ceil(lo));
            const int to = juce::jlimit(from, lastBin, (int) std::floor(hi));
            for (int k = from; k <= to; ++k)
                amplitude = juce::jmax(amplitude, magnitude[(size_t) k]);
        }
        const float db = 20.0f * std::log10(amplitude + 1.0e-10f);
        levels[c] = juce::jlimit(0.0f, 1.0f, (db - floorDb) / (ceilingDb - floorDb));
    }
}

float SonarAnalyser::levelAt(double hz) const noexcept
{
    if (levels.empty())
        return 0.0f;
    const FrequencyAxis axis { 0.0f, (float) levels.size() };
    const int column = juce::jlimit(0, (int) levels.size() - 1, (int) std::floor(axis.xAt(hz)));
    return levels[(size_t) column];
}

// ---- SonarView -----------------------------------------------------------------------------------------------
SonarView::SonarView(UiModel& m) : model(m), scratch((size_t) readChunk, 0.0f)
{
    setOpaque(true);
    setInterceptsMouseClicks(false, false);
}

SonarView::~SonarView()
{
    stopTimer();
}

void SonarView::setOverlay(const Overlay& newOverlay)
{
    if (newOverlay == overlay)
        return;
    overlay = newOverlay;
    repaint();
}

void SonarView::setHealthCurve(const std::vector<float>& notchDb, juce::Colour colour)
{
    const int h = getHeight();
    const int top = h - 8 - healthStripHeight;
    bool changed = colour != healthColour;
    for (size_t x = 0; x < healthY.size(); ++x)
    {
        int y = -1;
        if (x < notchDb.size() && std::isfinite(notchDb[x]) && top >= 0)
            y = top + juce::roundToInt(juce::jlimit(0.0f, 1.0f, notchDb[x] / healthFullScaleDb) * (float) (healthStripHeight - 2));
        changed = changed || y != healthY[x];
        healthY[x] = y;
    }
    healthColour = colour;
    if (changed)
        repaint();
}

void SonarView::clearHealthCurve()
{
    bool changed = false;
    for (auto& y : healthY)
    {
        changed = changed || y >= 0;
        y = -1;
    }
    if (changed)
        repaint();
}

int SonarView::healthCurveY(int column) const noexcept
{
    return juce::isPositiveAndBelow(column, (int) healthY.size()) ? healthY[(size_t) column] : -1;
}

void SonarView::updateRunning()
{
    if (isShowing())
    {
        if (!isTimerRunning())
            startTimer(frameIntervalMs);
    }
    else
    {
        stopTimer();
    }
}

void SonarView::timerTick()
{
    if (!isShowing()) // hidden, minimised or detached: no analysis until the owner's tick finds it showing again
    {
        stopTimer();
        return;
    }
    advance(juce::Time::getMillisecondCounterHiRes());
}

bool SonarView::advance(double nowMs)
{
    constexpr double interval = 1000.0 / maxFps, slackMs = 1.0;
    if (!frameDue && nowMs < nextFrameMs - slackMs)
        return false;
    // Keep the cadence (at most maxFps over any stretch); after a stall, start a fresh one instead of catching up.
    nextFrameMs = (!frameDue && nowMs < nextFrameMs + interval) ? nextFrameMs + interval : nowMs + interval;
    frameDue = false;
    drawFrame();
    return true;
}

void SonarView::drawFrame()
{
    // The engine pushes every block, silent or not, so "silent" means below silenceFloor, not "nothing arrived". A
    // silent chunk goes in as exact zeros: the picture then blanks deterministically and the display can go idle.
    int total = 0;
    bool heard = false;
    for (int i = 0; i < 8; ++i)
    {
        const int n = juce::jmin(model.readSonar(scratch.data(), readChunk), readChunk);
        if (n <= 0)
            break;
        float peak = 0.0f;
        for (int k = 0; k < n; ++k)
            peak = juce::jmax(peak, std::abs(scratch[(size_t) k]));
        if (peak >= silenceFloor)
        {
            analyser.push(scratch.data(), n);
            heard = true;
        }
        else
        {
            analyser.pushSilence(n);
        }
        total += n;
        if (n < readChunk)
            break;
    }
    const int w = spectrogram.getWidth(), h = spectrogram.getHeight();
    if (!heard && silentRows > h)
        return; // silent for longer than the visible history and the picture is blank: an idle display draws nothing
    if (total == 0) // no audio flowing: let the picture fade instead of repeating the last window
        analyser.pushSilence((int) (UiModel::sonarSampleRate / maxFps));
    analyser.analyse();

    float peak = 0.0f;
    for (const auto level : analyser.getLevels())
        peak = juce::jmax(peak, level);
    silentRows = peak > 0.0f ? 0 : silentRows + 1;

    if (w > 0 && h > 0)
    {
        if (h > 1)
            spectrogram.moveImageSection(0, 1, 0, 0, w, h - 1);
        const auto base = tokenColour(*this, Token::surfaceSunken);
        const auto clean = tokenColour(*this, Token::bandClean), amp = tokenColour(*this, Token::bandAmp);
        const auto below = clean.interpolatedWith(amp, overlay.ampBelow);
        const auto above = clean.interpolatedWith(amp, overlay.ampAbove);
        const auto& levels = analyser.getLevels();
        juce::Image::BitmapData row(spectrogram, 0, 0, w, 1, juce::Image::BitmapData::writeOnly);
        for (int x = 0; x < w && x < (int) levels.size(); ++x)
        {
            const auto& band = (overlay.splitX >= 0 && x < overlay.splitX) ? below : above;
            row.setPixelColour(x, 0, base.interpolatedWith(band, levels[(size_t) x]));
        }
    }
    ++framesDrawn;
    repaint();
}

void SonarView::clearSpectrogram()
{
    if (spectrogram.isValid())
        spectrogram.clear(spectrogram.getBounds(), tokenColour(*this, Token::surfaceSunken));
    repaint();
}

void SonarView::resized()
{
    const int w = juce::jmax(1, getWidth()), h = juce::jmax(1, getHeight());
    if (spectrogram.getWidth() != w || spectrogram.getHeight() != h)
    {
        // A software image: the frame writes pixels directly, which a GPU-backed image would turn into a copy.
        spectrogram = juce::Image(juce::Image::RGB, w, h, false, juce::SoftwareImageType());
        clearSpectrogram();
        analyser.setColumns(w, UiModel::sonarSampleRate);
        healthY.assign((size_t) w, -1);
    }
}

void SonarView::paint(juce::Graphics& g)
{
    // One image blit and plain rectangles, no paths or text: nothing allocates here beyond what JUCE's renderer
    // allocates for any blit (HeroDisplay tests hold it to that).
    g.drawImageAt(spectrogram, 0, 0);
    const int w = getWidth(), h = getHeight();
    const auto ink = tokenColour(*this, Token::ink);
    const auto clean = tokenColour(*this, Token::bandClean), amp = tokenColour(*this, Token::bandAmp);

    // Open-string ticks along the bottom edge (labelled by the display under the plot).
    for (int i = 0; i < (int) overlay.stringX.size(); ++i)
        if (const int x = overlay.stringX[(size_t) i]; x >= 0)
        {
            const bool lit = i == overlay.litString;
            g.setColour(lit ? tokenColour(*this, Token::accentStrong) : ink.withAlpha(0.55f));
            g.fillRect(x - (lit ? 1 : 0), h - (lit ? 10 : 7), lit ? 3 : 1, lit ? 10 : 7);
        }

    // Band level lines: each band's side of the Split line, or the full width while the line doesn't divide.
    const int split = overlay.splitActive && overlay.splitX >= 0 ? juce::jlimit(0, w, overlay.splitX) : -1;
    if (overlay.cleanLevelY >= 0)
    {
        g.setColour(clean.withAlpha(0.9f));
        g.fillRect(0, overlay.cleanLevelY, split >= 0 ? split : w, 1);
    }
    if (overlay.ampLevelY >= 0)
    {
        g.setColour(amp.withAlpha(0.9f));
        g.fillRect(split >= 0 ? split : 0, overlay.ampLevelY, split >= 0 ? w - split : w, 1);
    }

    // Sum health: the predicted notch per Split, a dip below the strip's baseline.
    g.setColour(healthColour);
    for (int x = 0; x < (int) healthY.size(); ++x)
        if (const int y = healthY[(size_t) x]; y >= 0)
            g.fillRect(x, y, 1, 2);

    // The Split line (the "thermocline").
    if (overlay.splitX >= 0)
    {
        g.setColour(ink.withAlpha(overlay.splitActive ? 0.9f : 0.3f));
        g.fillRect(overlay.splitX - 1, 0, 2, h);
    }
}
} // namespace umbriel::ui
