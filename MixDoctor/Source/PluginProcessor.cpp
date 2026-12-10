#include "PluginProcessor.h"
#include "PluginEditor.h"

MixDoctorProcessor::MixDoctorProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
}

void MixDoctorProcessor::prepareToPlay (double sampleRate, int)
{
    meter.prepare (sampleRate);
}

bool MixDoctorProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void MixDoctorProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    // Bản 1 chỉ đo, không thay đổi âm thanh: tín hiệu đi thẳng qua.
    const int numChannels = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();

    if (numChannels >= 2)
        meter.process (buffer.getReadPointer (0), buffer.getReadPointer (1), numSamples);
    else if (numChannels == 1)
        meter.process (buffer.getReadPointer (0), buffer.getReadPointer (0), numSamples);
}

juce::AudioProcessorEditor* MixDoctorProcessor::createEditor()
{
    return new MixDoctorEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new MixDoctorProcessor();
}
