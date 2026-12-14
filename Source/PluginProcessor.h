#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <vector>
#include "Analyzer.h"

class MelodyGrabberProcessor : public juce::AudioProcessor
{
public:
    enum class AnalysisState { idle, running, done, failed };

    MelodyGrabberProcessor();
    ~MelodyGrabberProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Melody Grabber"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // ---- gravação ----
    void startRecording();
    void stopRecording();
    void clearRecording();
    bool isRecording() const { return recording.load(); }
    bool isArmed() const { return armed.load(); }
    double getRecordedSeconds() const;
    float getLevel() const { return level.load(); }

    // ---- análise ----
    void runAnalysis();
    AnalysisState getAnalysisState() const { return state.load(); }
    float getAnalysisProgress() const { return progress.load(); }
    int getResultVersion() const { return resultVersion.load(); }
    AnalysisResult getResult() const;
    juce::File getMidiFile() const;

    juce::AudioProcessorValueTreeState apvts;

private:
    class AnalysisThread;
    friend class AnalysisThread;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void finishAnalysis (AnalysisResult&& r);
    void failAnalysis (const juce::String& message);

    static constexpr int maxRecordSeconds = 300; // 5 minutos

    std::vector<float> recorded;   // áudio mono BRUTO (o ganho é aplicado só na análise)
    std::atomic<int>    writePos { 0 };
    std::atomic<bool>   recording { false }, armed { false }, startedBySync { false };
    std::atomic<float>  level { 0.0f };
    std::atomic<double> sr { 44100.0 };

    std::atomic<AnalysisState> state { AnalysisState::idle };
    std::atomic<float> progress { 0.0f };
    std::atomic<int> resultVersion { 0 };

    mutable juce::CriticalSection lock;
    AnalysisResult lastResult;
    juce::File midiFile;
    int midiCounter = 0;

    std::unique_ptr<AnalysisThread> thread;

    std::atomic<float> *pGain = nullptr, *pSens = nullptr, *pMinMs = nullptr,
                       *pLow = nullptr, *pHigh = nullptr, *pBpm = nullptr, *pSync = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MelodyGrabberProcessor)
};
