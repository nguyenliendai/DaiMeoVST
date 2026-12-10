#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "MixAnalysis.h"

class MixDoctorEditor : public juce::AudioProcessorEditor,
                        private juce::Timer
{
public:
    explicit MixDoctorEditor (MixDoctorProcessor&);
    ~MixDoctorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void drawSpectrum (juce::Graphics&, juce::Rectangle<int>);
    void drawMeters (juce::Graphics&, juce::Rectangle<int>);
    void drawIssues (juce::Graphics&, juce::Rectangle<int>);

    MixDoctorProcessor& proc;
    MixAnalysis analysis;
    MixMeter::Readings readings;
    juce::TextButton resetButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixDoctorEditor)
};
