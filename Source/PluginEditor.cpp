#include "PluginEditor.h"

namespace { juce::String T8 (const char* s) { return juce::String::fromUTF8 (s); } }

// ---------------------------------------------------------------------------
void MidiDragPad::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (ready ? juce::Colour (0xff2e7d32) : juce::Colour (0xff33333b));
    g.fillRoundedRectangle (r, 8.0f);
    g.setColour (ready ? juce::Colours::white : juce::Colours::grey);
    g.setFont (juce::Font (juce::FontOptions (16.0f, juce::Font::bold)));
    g.drawFittedText (ready ? T8 ("ARRASTE ESTE MIDI PARA O PIANO ROLL")
                            : T8 ("O MIDI aparece aqui depois da análise"),
                      getLocalBounds().reduced (8), juce::Justification::centred, 2);
}

void MidiDragPad::mouseDrag (const juce::MouseEvent& e)
{
    if (! ready || e.getDistanceFromDragStart() < 8 || ! getFile) return;
    const auto f = getFile();
    if (f.existsAsFile())
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this);
}

// ---------------------------------------------------------------------------
void MelodyGrabberEditor::setupSlider (juce::Slider& s, juce::Label& l, const juce::String& text, const juce::String& suffix)
{
    s.setSliderStyle (juce::Slider::LinearHorizontal);
    s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 20);
    s.setTextValueSuffix (suffix);
    addAndMakeVisible (s);
    l.setText (text, juce::dontSendNotification);
    l.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (l);
}

MelodyGrabberEditor::MelodyGrabberEditor (MelodyGrabberProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    setSize (540, 700);

    recordButton.setButtonText ("Gravar");
    stopButton.setButtonText ("Parar");
    clearButton.setButtonText ("Limpar");
    analyzeButton.setButtonText ("Analisar de novo");
    saveButton.setButtonText (T8 ("Salvar MIDI..."));
    for (auto* b : { &recordButton, &stopButton, &clearButton, &analyzeButton, &saveButton })
        addAndMakeVisible (b);

    recordButton.onClick  = [this] { proc.startRecording(); };
    stopButton.onClick    = [this] { proc.stopRecording(); };
    clearButton.onClick   = [this] { proc.clearRecording(); };
    analyzeButton.onClick = [this] { proc.runAnalysis(); };
    saveButton.onClick = [this]
    {
        const auto src = proc.getMidiFile();
        if (! src.existsAsFile()) return;
        chooser = std::make_unique<juce::FileChooser> (T8 ("Salvar MIDI"),
                      juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (src.getFileName()), "*.mid");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [src] (const juce::FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (f != juce::File()) src.copyFileTo (f.withFileExtension ("mid"));
                              });
    };

    syncToggle.setButtonText (T8 ("Gravar junto com o Play do FL (deixe o FL parado e clique em Gravar)"));
    addAndMakeVisible (syncToggle);

    setupSlider (gainSlider,    gainLabel,    "Ganho", " dB");
    setupSlider (sensSlider,    sensLabel,    "Sensibilidade", " %");
    setupSlider (minNoteSlider, minNoteLabel, T8 ("Duração mín."), " ms");
    setupSlider (lowSlider,     lowLabel,     "Nota mais grave", "");
    setupSlider (highSlider,    highLabel,    "Nota mais aguda", "");
    setupSlider (bpmSlider,     bpmLabel,     "BPM manual (0=auto)", "");

    for (auto* s : { &lowSlider, &highSlider })
    {
        s->setTextBoxIsEditable (false);
        s->textFromValueFunction = [] (double v) { return juce::MidiMessage::getMidiNoteName ((int) v, true, true, 5); };
    }

    aGain = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, "gain", gainSlider);
    aSens = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, "sensitivity", sensSlider);
    aMin  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, "minnote", minNoteSlider);
    aLow  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, "lownote", lowSlider);
    aHigh = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, "highnote", highSlider);
    aBpm  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, "manualbpm", bpmSlider);
    aSync = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, "syncplay", syncToggle);

    for (auto* l : { &statusLabel, &bpmResult, &keyResult, &scaleResult, &notesResult })
    {
        l->setJustificationType (juce::Justification::centredLeft);
        l->setFont (juce::Font (juce::FontOptions (16.0f)));
        addAndMakeVisible (l);
    }
    statusLabel.setFont (juce::Font (juce::FontOptions (16.0f, juce::Font::bold)));

    addAndMakeVisible (dragPad);
    dragPad.getFile = [this] { return proc.getMidiFile(); };

    shownVersion = -1;
    refreshResults();
    startTimerHz (30);
}

void MelodyGrabberEditor::refreshResults()
{
    using S = MelodyGrabberProcessor::AnalysisState;
    const auto r = proc.getResult();
    const auto st = proc.getAnalysisState();

    if (st == S::done && r.ok)
    {
        bpmResult.setText (T8 ("BPM do áudio: ") + juce::String (r.bpm, 1) + (r.bpmWasManual ? " (manual)" : ""), juce::dontSendNotification);
        keyResult.setText (T8 ("Tom do áudio: ") + r.keyName + (r.relativeName.isNotEmpty() ? "   |   relativo: " + r.relativeName : ""),
                           juce::dontSendNotification);
        scaleResult.setText (r.scaleNotes.isNotEmpty() ? "Escala: " + r.scaleNotes : juce::String(), juce::dontSendNotification);
        notesResult.setText (r.notes.empty() ? T8 ("Nenhuma nota detectada: aumente o ganho/sensibilidade ou use áudio mais limpo.")
                                             : "Notas detectadas: " + juce::String ((int) r.notes.size()),
                             juce::dontSendNotification);
    }
    else
    {
        bpmResult.setText (T8 ("BPM do áudio: --"), juce::dontSendNotification);
        keyResult.setText (T8 ("Tom do áudio: --"), juce::dontSendNotification);
        scaleResult.setText ("", juce::dontSendNotification);
        notesResult.setText (st == S::failed ? r.error : T8 ("Notas detectadas: --"), juce::dontSendNotification);
    }

    dragPad.ready = proc.getMidiFile().existsAsFile();
    dragPad.repaint();
    saveButton.setEnabled (dragPad.ready);
}

void MelodyGrabberEditor::timerCallback()
{
    using S = MelodyGrabberProcessor::AnalysisState;

    const float lv = proc.getLevel();
    shownLevel = lv > shownLevel ? lv : shownLevel * 0.85f;
    repaint (meterArea);

    const bool rec = proc.isRecording();
    if (wasRecording && ! rec && proc.getRecordedSeconds() > 0.5)
    {
        juce::Component::SafePointer<MelodyGrabberEditor> safe (this);
        juce::Timer::callAfterDelay (250, [safe] { if (safe != nullptr) safe->proc.runAnalysis(); });
    }
    wasRecording = rec;

    const auto st = proc.getAnalysisState();
    const double secs = proc.getRecordedSeconds();
    juce::String text;
    if (proc.isArmed())            text = T8 ("Aguardando você dar Play no FL Studio...");
    else if (rec)                  text = T8 ("Gravando... ") + juce::String (secs, 1) + " s";
    else if (st == S::running)     text = "Analisando... " + juce::String ((int) (proc.getAnalysisProgress() * 100.0f)) + " %";
    else if (st == S::done)        text = T8 ("Pronto! ") + juce::String (secs, 1) + T8 (" s analisados. Arraste o MIDI para o Piano Roll.");
    else if (st == S::failed)      text = T8 ("Não foi possível analisar.");
    else                           text = "Parado. Gravado: " + juce::String (secs, 1) + " s";
    statusLabel.setText (text, juce::dontSendNotification);

    recordButton.setEnabled (! rec && ! proc.isArmed() && st != S::running);
    stopButton.setEnabled (rec || proc.isArmed());
    clearButton.setEnabled (! rec && ! proc.isArmed());
    analyzeButton.setEnabled (! rec && ! proc.isArmed() && st != S::running && secs > 1.0);

    if (proc.getResultVersion() != shownVersion)
    {
        shownVersion = proc.getResultVersion();
        refreshResults();
    }
}

void MelodyGrabberEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff1e1e24));
    g.setColour (juce::Colours::white);
    g.setFont (juce::Font (juce::FontOptions (22.0f, juce::Font::bold)));
    g.drawText ("Melody Grabber", 16, 10, getWidth() - 32, 30, juce::Justification::centredLeft);

    g.setColour (juce::Colour (0xff33333b));
    g.fillRoundedRectangle (meterArea.toFloat(), 4.0f);

    const float db = juce::Decibels::gainToDecibels (shownLevel, -60.0f);
    const float norm = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
    g.setColour (norm > 0.95f ? juce::Colours::red : juce::Colours::limegreen);
    g.fillRoundedRectangle (meterArea.toFloat().withWidth ((float) meterArea.getWidth() * norm), 4.0f);
}

void MelodyGrabberEditor::resized()
{
    auto area = getLocalBounds().reduced (16);
    area.removeFromTop (36);

    meterArea = area.removeFromTop (16);
    area.removeFromTop (10);

    auto row = area.removeFromTop (34);
    const int w = (row.getWidth() - 30) / 4;
    recordButton.setBounds (row.removeFromLeft (w));  row.removeFromLeft (10);
    stopButton.setBounds (row.removeFromLeft (w));    row.removeFromLeft (10);
    clearButton.setBounds (row.removeFromLeft (w));   row.removeFromLeft (10);
    analyzeButton.setBounds (row);

    area.removeFromTop (6);
    syncToggle.setBounds (area.removeFromTop (26));
    area.removeFromTop (4);
    statusLabel.setBounds (area.removeFromTop (28));
    area.removeFromTop (6);

    auto addRow = [&] (juce::Label& l, juce::Slider& s)
    {
        auto r = area.removeFromTop (28);
        l.setBounds (r.removeFromLeft (160));
        s.setBounds (r);
        area.removeFromTop (4);
    };
    addRow (gainLabel, gainSlider);
    addRow (sensLabel, sensSlider);
    addRow (minNoteLabel, minNoteSlider);
    addRow (lowLabel, lowSlider);
    addRow (highLabel, highSlider);
    addRow (bpmLabel, bpmSlider);

    area.removeFromTop (10);
    bpmResult.setBounds (area.removeFromTop (26));
    keyResult.setBounds (area.removeFromTop (26));
    scaleResult.setBounds (area.removeFromTop (26));
    notesResult.setBounds (area.removeFromTop (26));

    area.removeFromTop (10);
    dragPad.setBounds (area.removeFromTop (70));
    area.removeFromTop (8);
    saveButton.setBounds (area.removeFromTop (30).removeFromLeft (160));
}
