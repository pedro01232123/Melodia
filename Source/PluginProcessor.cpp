#include "PluginProcessor.h"
#include "PluginEditor.h"

// Thread que roda a análise sem travar o FL Studio
class MelodyGrabberProcessor::AnalysisThread : public juce::Thread
{
public:
    AnalysisThread (MelodyGrabberProcessor& p, std::vector<float>&& a, double rate, AnalysisSettings s)
        : juce::Thread ("MelodyGrabber analysis"), proc (p), audio (std::move (a)), sampleRate (rate), settings (s) {}

    ~AnalysisThread() override { stopThread (15000); }

    void run() override
    {
        auto res = analyzeAudio (audio, sampleRate, settings, [this] (float p)
        {
            proc.progress.store (p);
            return ! threadShouldExit();
        });
        if (threadShouldExit()) return;
        proc.finishAnalysis (std::move (res));
    }

private:
    MelodyGrabberProcessor& proc;
    std::vector<float> audio;
    double sampleRate;
    AnalysisSettings settings;
};

MelodyGrabberProcessor::MelodyGrabberProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    pGain  = apvts.getRawParameterValue ("gain");
    pSens  = apvts.getRawParameterValue ("sensitivity");
    pMinMs = apvts.getRawParameterValue ("minnote");
    pLow   = apvts.getRawParameterValue ("lownote");
    pHigh  = apvts.getRawParameterValue ("highnote");
    pBpm   = apvts.getRawParameterValue ("manualbpm");
    pSync  = apvts.getRawParameterValue ("syncplay");
}

MelodyGrabberProcessor::~MelodyGrabberProcessor()
{
    thread.reset();
}

juce::AudioProcessorValueTreeState::ParameterLayout MelodyGrabberProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "gain", 1 }, "Ganho",
                    juce::NormalisableRange<float> (0.0f, 36.0f, 0.1f), 0.0f));
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "sensitivity", 1 }, "Sensibilidade",
                    juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 50.0f));
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "minnote", 1 }, "Duracao minima",
                    juce::NormalisableRange<float> (20.0f, 400.0f, 1.0f), 60.0f));
    layout.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "lownote", 1 }, "Nota grave", 24, 96, 36));
    layout.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "highnote", 1 }, "Nota aguda", 36, 108, 84));
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "manualbpm", 1 }, "BPM manual",
                    juce::NormalisableRange<float> (0.0f, 300.0f, 0.1f), 0.0f));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "syncplay", 1 }, "Sincronizar com play", true));

    return layout;
}

void MelodyGrabberProcessor::prepareToPlay (double sampleRate, int)
{
    // Só realoca se mudou a taxa: o FL chama isto várias vezes e não podemos perder a gravação.
    if (recorded.empty() || sr.load() != sampleRate)
    {
        recording.store (false);
        armed.store (false);
        sr.store (sampleRate);
        recorded.assign ((size_t) (sampleRate * maxRecordSeconds), 0.0f);
        writePos.store (0);
    }
}

bool MelodyGrabberProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return out == layouts.getMainInputChannelSet();
}

void MelodyGrabberProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    // Sincronização com o Play do FL Studio
    if (armed.load() || (recording.load() && startedBySync.load()))
    {
        bool playing = false;
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
                playing = pos->getIsPlaying();

        if (armed.load() && playing)
        {
            armed.store (false);
            startedBySync.store (true);
            writePos.store (0);
            recording.store (true);
        }
        else if (recording.load() && startedBySync.load() && ! playing)
        {
            recording.store (false);        // o FL parou: encerra e o editor dispara a análise
            startedBySync.store (false);
        }
    }

    const int numSamples  = buffer.getNumSamples();
    const int numChannels = juce::jmin (buffer.getNumChannels(), getTotalNumInputChannels());
    if (numChannels == 0) return;

    const bool rec = recording.load();
    const int  cap = (int) recorded.size();
    int pos = writePos.load();
    float peak = 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        float s = 0.0f;
        for (int c = 0; c < numChannels; ++c)
            s += buffer.getReadPointer (c)[i];
        s /= (float) numChannels;

        peak = juce::jmax (peak, std::abs (s));
        if (rec && pos < cap)
            recorded[(size_t) pos++] = s;
    }

    if (rec)
    {
        writePos.store (pos);
        if (pos >= cap) recording.store (false);   // buffer cheio
    }
    level.store (peak);
    // O áudio passa direto, sem alteração.
}

void MelodyGrabberProcessor::startRecording()
{
    thread.reset();                 // cancela análise em andamento
    state.store (AnalysisState::idle);
    writePos.store (0);
    startedBySync.store (false);

    if (pSync->load() > 0.5f) { recording.store (false); armed.store (true); }
    else                      { armed.store (false);     recording.store (true); }
}

void MelodyGrabberProcessor::stopRecording()
{
    armed.store (false);
    recording.store (false);
    startedBySync.store (false);
}

void MelodyGrabberProcessor::clearRecording()
{
    stopRecording();
    thread.reset();
    writePos.store (0);
    state.store (AnalysisState::idle);
    {
        const juce::ScopedLock sl (lock);
        lastResult = AnalysisResult();
        midiFile = juce::File();
    }
    resultVersion.fetch_add (1);
}

double MelodyGrabberProcessor::getRecordedSeconds() const
{
    const double rate = sr.load();
    return rate > 0.0 ? (double) writePos.load() / rate : 0.0;
}

void MelodyGrabberProcessor::runAnalysis()
{
    if (recording.load() || armed.load()) return;

    const int n = writePos.load();
    if (n < (int) sr.load())    // menos de 1 s
    {
        failAnalysis (juce::String::fromUTF8 ("Grave pelo menos 1 segundo de áudio antes de analisar."));
        return;
    }

    thread.reset();

    AnalysisSettings s;
    s.gainDb      = pGain->load();
    s.sensitivity = pSens->load();
    s.minNoteMs   = pMinMs->load();
    s.lowNote     = (int) std::lround (pLow->load());
    s.highNote    = (int) std::lround (pHigh->load());
    s.manualBpm   = pBpm->load();

    std::vector<float> copy (recorded.begin(), recorded.begin() + n);
    progress.store (0.0f);
    state.store (AnalysisState::running);
    thread = std::make_unique<AnalysisThread> (*this, std::move (copy), sr.load(), s);
    thread->startThread();
}

void MelodyGrabberProcessor::failAnalysis (const juce::String& message)
{
    {
        const juce::ScopedLock sl (lock);
        lastResult = AnalysisResult();
        lastResult.error = message;
        midiFile = juce::File();
    }
    state.store (AnalysisState::failed);
    resultVersion.fetch_add (1);
}

void MelodyGrabberProcessor::finishAnalysis (AnalysisResult&& r)
{
    if (! r.ok)
    {
        failAnalysis (r.error);
        return;
    }

    juce::File f;
    if (! r.notes.empty())
    {
        auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("MelodyGrabber");
        dir.createDirectory();
        const juce::String name = "Melodia_" + juce::String ((int) std::lround (r.bpm)) + "BPM_"
                                + r.keyShort + "_" + juce::String (++midiCounter) + ".mid";
        f = dir.getChildFile (juce::File::createLegalFileName (name));
        if (! writeMidiFile (r, f)) f = juce::File();
    }

    {
        const juce::ScopedLock sl (lock);
        lastResult = std::move (r);
        midiFile = f;
    }
    state.store (AnalysisState::done);
    resultVersion.fetch_add (1);
}

AnalysisResult MelodyGrabberProcessor::getResult() const
{
    const juce::ScopedLock sl (lock);
    return lastResult;
}

juce::File MelodyGrabberProcessor::getMidiFile() const
{
    const juce::ScopedLock sl (lock);
    return midiFile;
}

juce::AudioProcessorEditor* MelodyGrabberProcessor::createEditor()
{
    return new MelodyGrabberEditor (*this);
}

void MelodyGrabberProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void MelodyGrabberProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new MelodyGrabberProcessor();
}
