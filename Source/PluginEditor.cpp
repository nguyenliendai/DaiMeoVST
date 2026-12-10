#include "PluginEditor.h"

namespace
{
    const juce::Colour bgColour     { 0xff14171c };
    const juce::Colour panelColour  { 0xff1d2229 };
    const juce::Colour gridColour   { 0xff2c343e };
    const juce::Colour textColour   { 0xffd7dde5 };
    const juce::Colour dimColour    { 0xff8a95a3 };
    const juce::Colour accentColour { 0xff4fd1c5 };
    const juce::Colour goodColour   { 0xff6bdc8b };
    const juce::Colour warnColour   { 0xffffc857 };
    const juce::Colour errorColour  { 0xffff5d5d };
    const juce::Colour infoColour   { 0xff7aa2ff };

    juce::Colour colourFor (Issue::Severity s)
    {
        switch (s)
        {
            case Issue::Severity::error: return errorColour;
            case Issue::Severity::warn:  return warnColour;
            case Issue::Severity::info:  return infoColour;
            case Issue::Severity::good:  return goodColour;
        }
        return textColour;
    }

    juce::String levelText (float v, const char* unit)
    {
        if (v <= -99.0f)
            return juce::String::fromUTF8 ("—");
        return juce::String (v, 1) + " " + unit;
    }
}

MixDoctorEditor::MixDoctorEditor (MixDoctorProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    setSize (940, 600);

    resetButton.setButtonText (vi ("Đặt lại"));
    resetButton.onClick = [this] { proc.meter.requestReset(); };
    addAndMakeVisible (resetButton);

    startTimerHz (30);
}

MixDoctorEditor::~MixDoctorEditor()
{
    stopTimer();
}

void MixDoctorEditor::timerCallback()
{
    readings = proc.meter.readings();
    analysis.update (proc.meter);
    repaint();
}

void MixDoctorEditor::resized()
{
    resetButton.setBounds (getWidth() - 16 - 90, 10, 90, 26);
}

void MixDoctorEditor::paint (juce::Graphics& g)
{
    g.fillAll (bgColour);

    g.setColour (textColour);
    g.setFont (juce::Font (juce::FontOptions (20.0f, juce::Font::bold)));
    g.drawText (vi ("Mix Doctor"), 16, 8, 200, 30, juce::Justification::centredLeft);

    g.setColour (dimColour);
    g.setFont (13.0f);
    g.drawText (vi ("Phân tích bản mix trên master bus (Bản 1: chỉ đo và gợi ý, không thay đổi âm thanh)"),
                140, 8, getWidth() - 280, 30, juce::Justification::centredLeft);

    drawSpectrum (g, { 16, 48, 560, 312 });
    drawMeters (g, { 592, 48, 332, 312 });
    drawIssues (g, { 16, 372, 908, 216 });
}

void MixDoctorEditor::drawSpectrum (juce::Graphics& g, juce::Rectangle<int> area)
{
    g.setColour (panelColour);
    g.fillRoundedRectangle (area.toFloat(), 8.0f);

    auto plot = area.reduced (12, 10).withTrimmedTop (38).withTrimmedBottom (16);

    const float minDb = -100.0f, maxDb = -20.0f;
    const float minHz = 20.0f, maxHz = 20000.0f;
    const float logRange = std::log (maxHz / minHz);

    auto mapX = [&] (float hz)
    {
        return (float) plot.getX() + (float) plot.getWidth() * std::log (hz / minHz) / logRange;
    };
    auto mapY = [&] (float db)
    {
        const float t = juce::jlimit (0.0f, 1.0f, (db - minDb) / (maxDb - minDb));
        return (float) plot.getBottom() - (float) plot.getHeight() * t;
    };

    // Lưới
    g.setFont (10.0f);
    for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
    {
        const float x = mapX (hz);
        g.setColour (gridColour);
        g.drawVerticalLine ((int) x, (float) plot.getY(), (float) plot.getBottom());
        g.setColour (dimColour);
        const juce::String label = hz >= 1000.0f ? juce::String ((int) (hz / 1000.0f)) + "k"
                                                 : juce::String ((int) hz);
        g.drawText (label, (int) x - 20, plot.getBottom() + 1, 40, 14, juce::Justification::centred);
    }
    for (float db = -90.0f; db <= -30.0f; db += 20.0f)
    {
        g.setColour (gridColour);
        g.drawHorizontalLine ((int) mapY (db), (float) plot.getX(), (float) plot.getRight());
    }

    // Dải tần và độ lệch so với mục tiêu
    for (int b = 0; b < MixAnalysis::numBands; ++b)
    {
        const auto& band = MixAnalysis::bands[(size_t) b];
        const float x0 = mapX (band.lo), x1 = mapX (band.hi);
        juce::Rectangle<float> strip (x0 + 1.0f, (float) area.getY() + 8.0f, x1 - x0 - 2.0f, 28.0f);

        juce::Colour c = dimColour;
        if (analysis.signalPresent)
        {
            const float dev = std::abs (analysis.bandDev[(size_t) b]);
            c = dev < 3.0f ? goodColour : (dev < 5.0f ? warnColour : errorColour);
        }

        g.setColour (c.withAlpha (0.18f));
        g.fillRoundedRectangle (strip, 4.0f);
        g.setColour (c);
        g.setFont (10.0f);
        g.drawText (band.shortName, strip.toNearestInt().removeFromTop (14), juce::Justification::centred);
        if (analysis.signalPresent)
        {
            const float dev = analysis.bandDev[(size_t) b];
            g.drawText ((dev > 0 ? "+" : "") + juce::String (dev, 1),
                        strip.toNearestInt().withTrimmedTop (13), juce::Justification::centred);
        }
    }

    // Đường phổ (có bù độ dốc 4.5 dB/octave cho dễ nhìn)
    const double binHz = analysis.sampleRate / (double) MixAnalysis::fftSize;
    juce::Path path;
    bool started = false;
    const int w = plot.getWidth();
    for (int px = 0; px <= w; px += 2)
    {
        const float f = minHz * std::pow (maxHz / minHz, (float) px / (float) w);
        const int b0 = juce::jlimit (1, MixAnalysis::numBins - 1, (int) (f * 0.9439f / binHz));
        const int b1 = juce::jlimit (b0, MixAnalysis::numBins - 1, (int) std::ceil (f * 1.0595f / binHz));

        double p = 0.0;
        for (int k = b0; k <= b1; ++k)
            p += analysis.dispMid[(size_t) k] + analysis.dispSide[(size_t) k];
        p /= (double) (b1 - b0 + 1);

        const float db = 10.0f * std::log10 ((float) p + 1e-12f) + 4.5f * std::log2 (f / 1000.0f);
        const float x = (float) plot.getX() + (float) px;
        const float y = mapY (db);

        if (! started) { path.startNewSubPath (x, y); started = true; }
        else           { path.lineTo (x, y); }
    }

    juce::Path fill (path);
    fill.lineTo ((float) plot.getRight(), (float) plot.getBottom());
    fill.lineTo ((float) plot.getX(), (float) plot.getBottom());
    fill.closeSubPath();

    g.setGradientFill (juce::ColourGradient (accentColour.withAlpha (0.35f), 0.0f, (float) plot.getY(),
                                             accentColour.withAlpha (0.0f), 0.0f, (float) plot.getBottom(), false));
    g.fillPath (fill);
    g.setColour (accentColour);
    g.strokePath (path, juce::PathStrokeType (1.6f));
}

void MixDoctorEditor::drawMeters (juce::Graphics& g, juce::Rectangle<int> area)
{
    g.setColour (panelColour);
    g.fillRoundedRectangle (area.toFloat(), 8.0f);

    auto r = area.reduced (14, 12);

    auto row = [&] (const juce::String& label, const juce::String& value, juce::Colour c = textColour)
    {
        auto line = r.removeFromTop (24);
        g.setFont (13.0f);
        g.setColour (dimColour);
        g.drawText (label, line, juce::Justification::centredLeft);
        g.setColour (c);
        g.drawText (value, line, juce::Justification::centredRight);
    };

    g.setColour (accentColour);
    g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
    g.drawText (vi ("ĐO ĐẠC"), r.removeFromTop (20), juce::Justification::centredLeft);

    row ("Momentary (400 ms)", levelText (readings.momentary, "LUFS"));
    row ("Short-term (3 s)", levelText (readings.shortTerm, "LUFS"));
    row ("Integrated", levelText (readings.integrated, "LUFS"));

    const bool clipped = readings.clipCount > 0;
    row ("Peak", levelText (readings.peak, "dBFS"));
    row ("Peak hold", levelText (readings.peakHold, "dBFS"), readings.peakHold > -1.0f ? warnColour : textColour);
    row (vi ("Mẫu clipping"), juce::String (readings.clipCount), clipped ? errorColour : textColour);

    if (readings.integrated > -70.0f && readings.peakHold > -99.0f)
        row ("PLR (peak - integrated)", juce::String (readings.peakHold - readings.integrated, 1) + " dB");
    else
        row ("PLR (peak - integrated)", juce::String::fromUTF8 ("—"));

    r.removeFromTop (6);

    // Thanh tương quan pha
    {
        auto line = r.removeFromTop (22);
        g.setFont (13.0f);
        g.setColour (dimColour);
        g.drawText (vi ("Tương quan L/R"), line.removeFromLeft (110), juce::Justification::centredLeft);
        g.setColour (textColour);
        g.drawText (juce::String (readings.correlation, 2), line.removeFromRight (44), juce::Justification::centredRight);

        auto bar = line.reduced (4, 8).toFloat();
        g.setColour (gridColour);
        g.fillRoundedRectangle (bar, 2.0f);

        const float cx = bar.getCentreX();
        const float x = bar.getX() + bar.getWidth() * (readings.correlation * 0.5f + 0.5f);
        const juce::Colour c = readings.correlation < 0.0f ? errorColour : (readings.correlation < 0.3f ? warnColour : goodColour);
        g.setColour (c);
        g.fillRect (juce::Rectangle<float> (std::min (cx, x), bar.getY(), std::abs (x - cx), bar.getHeight()));
        g.setColour (textColour);
        g.fillRect (cx - 0.5f, bar.getY() - 2.0f, 1.0f, bar.getHeight() + 4.0f);
    }

    const float bal = readings.balanceDb;
    row (vi ("Cân bằng L/R"),
         std::abs (bal) < 0.1f ? juce::String ("0.0 dB") : juce::String (std::abs (bal), 1) + (bal > 0 ? vi (" dB (lệch trái)") : vi (" dB (lệch phải)")),
         std::abs (bal) > 1.5f ? warnColour : textColour);
    row (vi ("Năng lượng Side"), juce::String (readings.sideFraction * 100.0f, 0) + "%");
    row (vi ("Side/Mid < 150 Hz"), analysis.signalPresent ? juce::String (analysis.lowSideDb, 1) + " dB" : juce::String::fromUTF8 ("—"),
         (analysis.signalPresent && analysis.lowSideDb > -12.0f) ? warnColour : textColour);
}

void MixDoctorEditor::drawIssues (juce::Graphics& g, juce::Rectangle<int> area)
{
    g.setColour (panelColour);
    g.fillRoundedRectangle (area.toFloat(), 8.0f);

    auto r = area.reduced (14, 10);

    g.setColour (accentColour);
    g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
    g.drawText (vi ("NHẬN XÉT VÀ GỢI Ý"), r.removeFromTop (22), juce::Justification::centredLeft);

    const int maxRows = 5;
    const int rows = std::min ((int) analysis.issues.size(), maxRows);

    g.setFont (13.0f);
    for (int i = 0; i < rows; ++i)
    {
        const auto& issue = analysis.issues[(size_t) i];
        auto line = r.removeFromTop (34);

        g.setColour (colourFor (issue.severity));
        g.fillEllipse ((float) line.getX() + 2.0f, (float) line.getY() + 7.0f, 9.0f, 9.0f);

        g.setColour (textColour);
        g.drawFittedText (issue.text, line.withTrimmedLeft (20), juce::Justification::topLeft, 2);
    }

    if ((int) analysis.issues.size() > maxRows)
    {
        g.setColour (dimColour);
        g.drawText (vi ("… và ") + juce::String ((int) analysis.issues.size() - maxRows) + vi (" gợi ý khác (xử lý các mục trên trước)"),
                    r.removeFromTop (20), juce::Justification::centredLeft);
    }
}
