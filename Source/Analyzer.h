#pragma once
#include <juce_core/juce_core.h>
#include <functional>
#include <vector>

struct AnalysisSettings
{
    float gainDb      = 0.0f;   // ganho aplicado ao áudio gravado antes de analisar
    float sensitivity = 50.0f;  // 0..100 (mais alto = detecta mais notas, inclusive as fracas)
    float minNoteMs   = 60.0f;  // notas mais curtas que isso são descartadas
    int   lowNote     = 36;     // nota MIDI mais grave procurada
    int   highNote    = 84;     // nota MIDI mais aguda procurada
    float manualBpm   = 0.0f;   // 0 = usar o BPM detectado
};

struct DetectedNote
{
    double startSec = 0.0;
    double durSec   = 0.0;
    int    midi     = 60;
    int    velocity = 100;
};

struct AnalysisResult
{
    bool ok = false;
    juce::String error;

    double bpm = 0.0;
    bool   bpmWasManual = false;

    int  keyRoot = 0;
    bool keyMinor = false;
    juce::String keyName;       // ex.: "Lá menor (Am)"
    juce::String keyShort;      // ex.: "Am"
    juce::String relativeName;  // ex.: "Dó maior (C)"
    juce::String scaleNotes;    // ex.: "Lá Si Dó Ré Mi Fá Sol"

    std::vector<DetectedNote> notes;
    double durationSec = 0.0;
};

using ProgressFn = std::function<bool (float)>; // devolve false para cancelar

// Analisa o áudio mono gravado: notas (monofônico, com máxima precisão), BPM e tom.
AnalysisResult analyzeAudio (const std::vector<float>& mono, double sampleRate,
                             const AnalysisSettings& settings, const ProgressFn& progress);

// Escreve um arquivo .mid (tempo = BPM do resultado, 960 ticks por semínima, sem quantizar).
bool writeMidiFile (const AnalysisResult& result, const juce::File& file);
