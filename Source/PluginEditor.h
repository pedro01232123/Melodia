#pragma once
#include "PluginProcessor.h"

// Área que você arrasta para o Piano Roll do FL Studio
class MidiDragPad : public juce::Component
{
public:
    std::function<juce::File()> getFile;

    void paint (juce::Graphics& g) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseEnter (const juce::MouseEvent&) override { setMouseCursor (ready ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor); }

    bool ready = false;
};

class MelodyGrabberEditor : public juce::AudioProcessorEditor,
                            private juce::Timer
{
public:
    explicit MelodyGrabberEditor (MelodyGrabberProcessor&);
    ~MelodyGrabberEditor() override = default;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void refreshResults();
    void setupSlider (juce::Slider&, juce::Label&, const juce::String& text, const juce::String& suffix);

    MelodyGrabberProcessor& proc;

    juce::TextButton recordButton, stopButton, clearButton, analyzeButton, saveButton;
    juce::ToggleButton syncToggle;
    juce::Slider gainSlider, sensSlider, minNoteSlider, lowSlider, highSlider, bpmSlider;
    juce::Label gainLabel, sensLabel, minNoteLabel, lowLabel, highLabel, bpmLabel;
    juce::Label statusLabel, bpmResult, keyResult, scaleResult, notesResult;
    MidiDragPad dragPad;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> aGain, aSens, aMin, aLow, aHigh, aBpm;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> aSync;
    std::unique_ptr<juce::FileChooser> chooser;

    float shownLevel = 0.0f;
    bool wasRecording = false;
    int shownVersion = -1;
    juce::Rectangle<int> meterArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MelodyGrabberEditor)
};
