#include "Analyzer.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>

namespace
{
constexpr double kPi = 3.14159265358979323846;

juce::String T8 (const char* s) { return juce::String::fromUTF8 (s); }

const char* kNamePt[12] = { "Dó", "Dó#", "Ré", "Ré#", "Mi", "Fá", "Fá#", "Sol", "Sol#", "Lá", "Lá#", "Si" };
const char* kNameEn[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

float medianOf (std::vector<float> v)
{
    if (v.empty()) return 0.0f;
    const size_t m = v.size() / 2;
    std::nth_element (v.begin(), v.begin() + (long) m, v.end());
    return v[m];
}

// ---------------------------------------------------------------------------
// Reduz a taxa de amostragem (filtro passa-baixa sinc janelado + decimação)
// e aplica o ganho de análise.
std::vector<float> downsample (const std::vector<float>& x, int ds, float gainLin)
{
    if (ds <= 1)
    {
        std::vector<float> y (x.size());
        for (size_t i = 0; i < x.size(); ++i) y[i] = x[i] * gainLin;
        return y;
    }

    const int L = 16 * ds + 1, M = L / 2;
    std::vector<double> h ((size_t) L);
    const double fc = 0.45 / ds;
    double sum = 0.0;
    for (int n = 0; n < L; ++n)
    {
        const double t = n - M;
        const double s = (n == M) ? 2.0 * fc : std::sin (2.0 * kPi * fc * t) / (kPi * t);
        const double w = 0.54 - 0.46 * std::cos (2.0 * kPi * n / (L - 1));
        h[(size_t) n] = s * w;
        sum += h[(size_t) n];
    }
    for (auto& v : h) v /= sum;

    const int outN = (int) (x.size() / (size_t) ds);
    const int inN = (int) x.size();
    std::vector<float> y ((size_t) outN);
    for (int j = 0; j < outN; ++j)
    {
        const int c = j * ds;
        double acc = 0.0;
        for (int n = 0; n < L; ++n)
        {
            const int idx = c + n - M;
            if (idx >= 0 && idx < inN) acc += h[(size_t) n] * x[(size_t) idx];
        }
        y[(size_t) j] = (float) acc * gainLin;
    }
    return y;
}

// ---------------------------------------------------------------------------
// Rastreamento de pitch (YIN) – um valor de nota MIDI (fracionária) a cada ~10 ms
struct PitchTrack
{
    std::vector<float> midi, envDb;
    std::vector<unsigned char> voiced;
    int nFrames = 0, hop = 0, W = 0;
    double srD = 0.0;
    float peakDb = -100.0f, gateDb = -100.0f;
};

bool trackPitch (const std::vector<float>& x, double srD, const AnalysisSettings& s,
                 const ProgressFn& prog, float p0, float p1, PitchTrack& t)
{
    const double fLow  = 440.0 * std::pow (2.0, (s.lowNote  - 69) / 12.0);
    const double fHigh = 440.0 * std::pow (2.0, (s.highNote - 69) / 12.0);
    const int tauMax = std::max (8, (int) std::ceil (srD / (fLow * 0.9)));
    const int tauMin = std::max (2, (int) std::floor (srD / (fHigh * 1.1)));
    const int W   = juce::jlimit (384, 1024, 2 * tauMax);
    const int hop = std::max (16, (int) std::lround (0.010 * srD));
    const int N   = (int) x.size();
    if (N < W + tauMax + 1) return false;

    const int nF = (N - W - tauMax) / hop + 1;
    t.nFrames = nF; t.hop = hop; t.W = W; t.srD = srD;
    t.midi.assign ((size_t) nF, 0.0f);
    t.voiced.assign ((size_t) nF, 0);
    t.envDb.assign ((size_t) nF, -120.0f);

    // 1) nível (RMS) de cada quadro
    for (int i = 0; i < nF; ++i)
    {
        const float* a = &x[(size_t) i * (size_t) hop];
        double e = 0.0;
        for (int j = 0; j < W; ++j) e += (double) a[j] * a[j];
        t.envDb[(size_t) i] = 20.0f * std::log10 ((float) std::sqrt (e / W) + 1e-9f);
    }

    // 2) porta de ruído: relativa ao pico (percentil 98) e com piso absoluto
    {
        std::vector<float> sorted = t.envDb;
        std::sort (sorted.begin(), sorted.end());
        t.peakDb = sorted[(size_t) (0.98 * (nF - 1))];
        const float rel = 20.0f + 0.4f * s.sensitivity;   // sens 0 -> 20 dB, 100 -> 60 dB
        t.gateDb = std::max (t.peakDb - rel, -75.0f);
    }

    // 3) YIN nos quadros acima da porta
    const float thr = 0.10f + 0.20f * s.sensitivity / 100.0f;
    std::vector<float> d ((size_t) tauMax + 2), cm ((size_t) tauMax + 2);

    for (int i = 0; i < nF; ++i)
    {
        if ((i % 200) == 0 && ! prog (p0 + (p1 - p0) * (float) i / (float) nF)) return false;
        if (t.envDb[(size_t) i] < t.gateDb) continue;

        const float* a = &x[(size_t) i * (size_t) hop];
        for (int tau = 1; tau <= tauMax; ++tau)
        {
            const float* b = a + tau;
            double sum = 0.0;
            for (int j = 0; j < W; ++j) { const float df = a[j] - b[j]; sum += (double) df * df; }
            d[(size_t) tau] = (float) sum;
        }

        double running = 0.0;
        cm[0] = 1.0f;
        for (int tau = 1; tau <= tauMax; ++tau)
        {
            running += d[(size_t) tau];
            cm[(size_t) tau] = running > 1e-12 ? (float) (d[(size_t) tau] * tau / running) : 1.0f;
        }

        int tau = -1;
        for (int k = tauMin; k < tauMax; ++k)
        {
            if (cm[(size_t) k] < thr)
            {
                while (k + 1 < tauMax && cm[(size_t) k + 1] < cm[(size_t) k]) ++k;
                tau = k;
                break;
            }
        }
        if (tau < 0) continue;

        float tf = (float) tau;
        if (tau > 1 && tau < tauMax)
        {
            const float A = cm[(size_t) tau - 1], B = cm[(size_t) tau], C = cm[(size_t) tau + 1];
            const float den = A - 2.0f * B + C;
            if (std::fabs (den) > 1e-9f) tf += juce::jlimit (-0.5f, 0.5f, 0.5f * (A - C) / den);
        }

        const double f0 = srD / tf;
        if (f0 < fLow * 0.95 || f0 > fHigh * 1.05) continue;

        t.midi[(size_t) i] = (float) (69.0 + 12.0 * std::log2 (f0 / 440.0));
        t.voiced[(size_t) i] = 1;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Transforma o rastro de pitch em notas (início, duração, altura, velocity)
std::vector<DetectedNote> extractNotes (const PitchTrack& t, const AnalysisSettings& s, double totalSec)
{
    const int nF = t.nFrames;

    // suaviza o pitch (mediana de 5 quadros)
    std::vector<float> pm = t.midi;
    for (int i = 0; i < nF; ++i)
    {
        if (! t.voiced[(size_t) i]) continue;
        float tmp[5]; int c = 0;
        for (int j = std::max (0, i - 2); j <= std::min (nF - 1, i + 2); ++j)
            if (t.voiced[(size_t) j]) tmp[c++] = t.midi[(size_t) j];
        std::sort (tmp, tmp + c);
        pm[(size_t) i] = tmp[c / 2];
    }

    // início de notas pela energia (para separar notas repetidas da mesma altura)
    std::vector<unsigned char> onset ((size_t) nF, 0);
    {
        const float onThr = 8.0f - 0.045f * s.sensitivity;
        int last = -100;
        for (int i = 1; i < nF; ++i)
        {
            float mn = 1000.0f;
            for (int j = std::max (0, i - 6); j < i; ++j) mn = std::min (mn, t.envDb[(size_t) j]);
            const float e = t.envDb[(size_t) i];
            if (e - mn > onThr && e >= t.envDb[(size_t) i - 1] && i - last > 6 && e > t.gateDb)
            {
                onset[(size_t) i] = 1;
                last = i;
            }
        }
    }

    struct Seg { int start = 0, end = 0; bool byOnset = false; std::vector<float> p, r; };
    std::vector<Seg> segs;
    Seg cur;
    bool active = false;
    int lastVoiced = -1;
    std::vector<float> pendP, pendR;
    int pendStart = -1;
    const int gapFrames = 3;

    auto closeSeg = [&] (int endExcl)
    {
        cur.end = endExcl;
        if (cur.end > cur.start && ! cur.p.empty()) segs.push_back (cur);
        active = false; pendP.clear(); pendR.clear();
    };
    auto openSeg = [&] (int start, bool byOnset)
    {
        cur = Seg(); cur.start = start; cur.byOnset = byOnset; active = true;
        pendP.clear(); pendR.clear();
    };

    for (int i = 0; i < nF; ++i)
    {
        if (! t.voiced[(size_t) i])
        {
            if (active && i - lastVoiced > gapFrames) closeSeg (lastVoiced + 1);
            pendP.clear(); pendR.clear();
            continue;
        }

        if (! active)
        {
            openSeg (i, false);
            cur.p.push_back (pm[(size_t) i]); cur.r.push_back (t.envDb[(size_t) i]);
            lastVoiced = i;
            continue;
        }

        const size_t n = cur.p.size();
        const size_t from = n > 12 ? n - 12 : 0;
        const float center = medianOf (std::vector<float> (cur.p.begin() + (long) from, cur.p.end()));

        if (std::fabs (pm[(size_t) i] - center) > 0.75f)   // possível troca de nota
        {
            if (pendP.empty()) pendStart = i;
            pendP.push_back (pm[(size_t) i]); pendR.push_back (t.envDb[(size_t) i]);
            lastVoiced = i;
            if (pendP.size() >= 3)
            {
                auto mm = std::minmax_element (pendP.begin(), pendP.end());
                if (*mm.second - *mm.first < 0.8f)         // 3 quadros estáveis numa altura nova
                {
                    const std::vector<float> np = pendP, nr = pendR;
                    const int ns = pendStart;
                    closeSeg (ns);
                    openSeg (ns, false);
                    cur.p = np; cur.r = nr;
                }
                else { pendP.erase (pendP.begin()); pendR.erase (pendR.begin()); ++pendStart; }
            }
            continue;
        }

        pendP.clear(); pendR.clear();

        if (onset[(size_t) i] && (i - cur.start) >= 6)      // nota repetida (mesma altura)
        {
            const int b = std::max (cur.start + 3, i - 1);
            closeSeg (b);
            openSeg (b, true);
        }
        cur.p.push_back (pm[(size_t) i]); cur.r.push_back (t.envDb[(size_t) i]);
        lastVoiced = i;
    }
    if (active) closeSeg (lastVoiced + 1);

    // segmentos -> notas
    struct Tmp { double start, end; int midi; int vel; bool byOnset; };
    std::vector<Tmp> tmp;
    const double pad = 0.2 * t.W / t.srD;   // compensa o atraso da janela de análise
    auto frameTime = [&] (int i) { return ((double) i * t.hop + t.W * 0.5) / t.srD; };

    for (const auto& sg : segs)
    {
        const double st = std::max (0.0, frameTime (sg.start) - pad);
        const double en = std::min (totalSec, frameTime (sg.end - 1) + pad);
        if ((en - st) * 1000.0 < s.minNoteMs) continue;

        const int m = (int) std::lround (medianOf (sg.p));
        if (m < s.lowNote || m > s.highNote) continue;

        double meanDb = 0.0;
        for (float r : sg.r) meanDb += r;
        meanDb /= (double) sg.r.size();
        const int vel = juce::jlimit (30, 127, (int) std::lround (100.0 + (meanDb - t.peakDb) * 1.5));
        tmp.push_back ({ st, en, m, vel, sg.byOnset });
    }

    // junta fragmentos da mesma nota que foram partidos sem querer
    std::vector<Tmp> out;
    for (const auto& n : tmp)
    {
        if (! out.empty() && out.back().midi == n.midi && ! n.byOnset && n.start - out.back().end < 0.08)
        {
            out.back().end = std::max (out.back().end, n.end);
            out.back().vel = std::max (out.back().vel, n.vel);
        }
        else out.push_back (n);
    }

    for (size_t i = 0; i + 1 < out.size(); ++i)
        if (out[i].end > out[i + 1].start) out[i].end = out[i + 1].start;

    std::vector<DetectedNote> notes;
    for (const auto& n : out)
        if (n.end - n.start >= 0.02)
            notes.push_back ({ n.start, n.end - n.start, n.midi, n.vel });
    return notes;
}

// ---------------------------------------------------------------------------
// BPM a partir do próprio áudio: fluxo espectral + autocorrelação + busca fina (0,1 BPM)
double estimateBpm (const std::vector<float>& x, double srD, const ProgressFn& prog, float p0, float p1)
{
    const int order = 9, N = 1 << order;
    const int hop = std::max (16, (int) std::lround (0.0058 * srD));
    const int total = (int) x.size();
    if (total < N + (int) (srD * 4.0)) return 0.0;   // menos de ~4 s: não dá para estimar

    const int nF = (total - N) / hop + 1;
    juce::dsp::FFT fft (order);
    juce::dsp::WindowingFunction<float> win ((size_t) N, juce::dsp::WindowingFunction<float>::hann);

    std::vector<float> buf ((size_t) 2 * N), prev ((size_t) N / 2 + 1, 0.0f), onset ((size_t) nF, 0.0f);
    for (int f = 0; f < nF; ++f)
    {
        if ((f % 500) == 0 && ! prog (p0 + (p1 - p0) * 0.6f * (float) f / (float) nF)) return 0.0;

        std::fill (buf.begin(), buf.end(), 0.0f);
        std::copy (x.begin() + (long) f * hop, x.begin() + (long) f * hop + N, buf.begin());
        win.multiplyWithWindowingTable (buf.data(), (size_t) N);
        fft.performRealOnlyForwardTransform (buf.data(), true);

        float flux = 0.0f;
        for (int k = 2; k <= N / 2; ++k)
        {
            const float mag = std::hypot (buf[(size_t) 2 * k], buf[(size_t) 2 * k + 1]);
            const float lm = std::log1p (30.0f * mag);
            const float df = lm - prev[(size_t) k];
            if (df > 0.0f) flux += df;
            prev[(size_t) k] = lm;
        }
        onset[(size_t) f] = flux;
    }

    const double hopSec = (double) hop / srD;

    // tira a média local e deixa só picos positivos
    std::vector<double> ps ((size_t) nF + 1, 0.0);
    for (int i = 0; i < nF; ++i) ps[(size_t) i + 1] = ps[(size_t) i] + onset[(size_t) i];
    const int w = std::max (1, (int) (0.5 / hopSec));
    std::vector<float> o ((size_t) nF);
    for (int i = 0; i < nF; ++i)
    {
        const int lo = std::max (0, i - w), hi = std::min (nF - 1, i + w);
        const double mean = (ps[(size_t) hi + 1] - ps[(size_t) lo]) / (hi - lo + 1);
        o[(size_t) i] = (float) std::max (0.0, onset[(size_t) i] - mean);
    }

    const int maxLag = std::min (nF - 2, (int) std::ceil (4.0 / hopSec) + 2);
    if (maxLag < 10) return 0.0;
    std::vector<double> acf ((size_t) maxLag + 1, 0.0);
    for (int l = 0; l <= maxLag; ++l)
    {
        double sum = 0.0;
        for (int i = 0; i + l < nF; ++i) sum += (double) o[(size_t) i] * o[(size_t) i + (size_t) l];
        acf[(size_t) l] = sum / (nF - l);
    }
    if (acf[0] <= 1e-12) return 0.0;
    for (auto& v : acf) v /= acf[0];

    double bestScore = -1.0, bestBpm = 0.0;
    for (int ib = 600; ib <= 2000; ++ib)
    {
        const double bpm = ib / 10.0;
        const double lag = 60.0 / bpm / hopSec;
        double sc = 0.0; int cnt = 0;
        for (int k = 1; k <= 4; ++k)
        {
            const double L = lag * k;
            if (L >= maxLag - 1) break;
            const int i0 = (int) std::floor (L);
            const double fr = L - i0;
            sc += acf[(size_t) i0] * (1.0 - fr) + acf[(size_t) i0 + 1] * fr;
            ++cnt;
        }
        if (cnt == 0) continue;
        sc /= cnt;
        const double prior = std::exp (-0.5 * std::pow (std::log2 (bpm / 125.0) / 0.9, 2.0));
        sc *= prior;
        if (sc > bestScore) { bestScore = sc; bestBpm = bpm; }
    }

    // DAWs costumam usar BPM inteiro: encaixa se estiver bem perto
    const double r = std::round (bestBpm);
    if (std::fabs (bestBpm - r) < 0.25) bestBpm = r;
    return bestBpm;
}

// ---------------------------------------------------------------------------
// Tom (Krumhansl-Schmuckler) a partir do espectro do áudio + das notas detectadas
bool estimateKey (const std::vector<float>& x, double srD, const std::vector<DetectedNote>& notes,
                  int& root, bool& minor)
{
    const int order = 12, N = 1 << order, hop = N / 2;
    struct Pk { float pitch, w; };
    std::vector<Pk> peaks;

    if ((int) x.size() >= N)
    {
        juce::dsp::FFT fft (order);
        juce::dsp::WindowingFunction<float> win ((size_t) N, juce::dsp::WindowingFunction<float>::hann);
        std::vector<float> buf ((size_t) 2 * N), mag ((size_t) N / 2 + 1);
        const int kLo = (int) std::ceil (80.0 * N / srD);
        const int kHi = std::min (N / 2 - 2, (int) std::floor (2000.0 * N / srD));

        for (int pos = 0; pos + N <= (int) x.size(); pos += hop)
        {
            std::fill (buf.begin(), buf.end(), 0.0f);
            std::copy (x.begin() + pos, x.begin() + pos + N, buf.begin());
            win.multiplyWithWindowingTable (buf.data(), (size_t) N);
            fft.performRealOnlyForwardTransform (buf.data(), true);

            float mx = 0.0f;
            for (int k = 0; k <= N / 2; ++k)
            {
                mag[(size_t) k] = std::hypot (buf[(size_t) 2 * k], buf[(size_t) 2 * k + 1]);
                if (k >= kLo && k <= kHi) mx = std::max (mx, mag[(size_t) k]);
            }
            if (mx < 1e-3f) continue;

            for (int k = kLo + 1; k < kHi; ++k)
            {
                const float a = mag[(size_t) k - 1], b = mag[(size_t) k], c = mag[(size_t) k + 1];
                if (b > a && b >= c && b > 0.05f * mx)
                {
                    const float den = a - 2.0f * b + c;
                    const float delta = std::fabs (den) > 1e-9f ? juce::jlimit (-0.5f, 0.5f, 0.5f * (a - c) / den) : 0.0f;
                    const double f = (k + delta) * srD / N;
                    peaks.push_back ({ (float) (69.0 + 12.0 * std::log2 (f / 440.0)), std::sqrt (b) });
                }
            }
        }
    }

    // afinação do áudio (desvio médio em relação ao semitom)
    double sx = 0.0, sy = 0.0;
    for (const auto& p : peaks)
    {
        const double dev = p.pitch - std::round (p.pitch);
        sx += p.w * std::cos (2.0 * kPi * dev);
        sy += p.w * std::sin (2.0 * kPi * dev);
    }
    const double tuning = peaks.empty() ? 0.0 : std::atan2 (sy, sx) / (2.0 * kPi);

    double chroma[12] = {}, pcp[12] = {};
    for (const auto& p : peaks)
    {
        const int pc = ((int) std::lround (p.pitch - tuning) % 12 + 12) % 12;
        chroma[pc] += p.w;
    }
    for (const auto& n : notes) pcp[n.midi % 12] += n.durSec;

    double cs = 0.0, ps = 0.0;
    for (int i = 0; i < 12; ++i) { cs += chroma[i]; ps += pcp[i]; }
    if (cs <= 0.0 && ps <= 0.0) return false;

    double v[12];
    for (int i = 0; i < 12; ++i)
        v[i] = (cs > 0.0 ? chroma[i] / cs : 0.0) + ((notes.size() >= 6 && ps > 0.0) ? 0.6 * pcp[i] / ps : 0.0);

    static const double majorP[12] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static const double minorP[12] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

    auto pearson = [&] (const double* prof, int r)
    {
        double ma = 0.0, mb = 0.0;
        for (int i = 0; i < 12; ++i) { ma += v[i]; mb += prof[i]; }
        ma /= 12.0; mb /= 12.0;
        double num = 0.0, da = 0.0, db = 0.0;
        for (int i = 0; i < 12; ++i)
        {
            const double a = v[i] - ma, b = prof[((i - r) % 12 + 12) % 12] - mb;
            num += a * b; da += a * a; db += b * b;
        }
        return (da > 0.0 && db > 0.0) ? num / std::sqrt (da * db) : -2.0;
    };

    double best = -3.0;
    for (int r = 0; r < 12; ++r)
    {
        const double a = pearson (majorP, r), b = pearson (minorP, r);
        if (a > best) { best = a; root = r; minor = false; }
        if (b > best) { best = b; root = r; minor = true; }
    }
    return best > -2.0;
}
} // namespace

// ===========================================================================
AnalysisResult analyzeAudio (const std::vector<float>& mono, double sampleRate,
                             const AnalysisSettings& sIn, const ProgressFn& progress)
{
    AnalysisResult R;
    AnalysisSettings s = sIn;
    s.lowNote  = juce::jlimit (24, 96, s.lowNote);
    s.highNote = juce::jlimit (s.lowNote + 12, 108, s.highNote);

    const double totalSec = (double) mono.size() / sampleRate;
    R.durationSec = totalSec;

    if (totalSec < 1.0) { R.error = T8 ("Áudio muito curto: grave pelo menos 1 segundo."); return R; }

    const float gainLin = juce::Decibels::decibelsToGain (s.gainDb);
    float peak = 0.0f;
    for (float v : mono) peak = std::max (peak, std::fabs (v));
    if (peak * gainLin < 1e-4f) { R.error = T8 ("Não chegou som no plugin. Ele está numa pista do mixer com o áudio tocando?"); return R; }

    const int ds = std::max (1, (int) std::lround (sampleRate / 11025.0));
    const double srD = sampleRate / ds;
    const std::vector<float> x = downsample (mono, ds, gainLin);
    if (! progress (0.05f)) { R.error = "Cancelado"; return R; }

    PitchTrack track;
    if (! trackPitch (x, srD, s, progress, 0.05f, 0.70f, track))
    {
        R.error = T8 ("Não foi possível analisar o áudio (muito curto ou cancelado).");
        return R;
    }

    R.notes = extractNotes (track, s, totalSec);
    if (! progress (0.72f)) { R.error = "Cancelado"; return R; }

    const double bpm = estimateBpm (x, srD, progress, 0.72f, 0.90f);
    if (s.manualBpm >= 20.0f) { R.bpm = s.manualBpm; R.bpmWasManual = true; }
    else R.bpm = bpm > 0.0 ? bpm : 120.0;
    if (! progress (0.92f)) { R.error = "Cancelado"; return R; }

    int root = 0; bool minor = false;
    if (estimateKey (x, srD, R.notes, root, minor))
    {
        R.keyRoot = root; R.keyMinor = minor;
        R.keyName  = T8 (kNamePt[root]) + (minor ? T8 (" menor (") : T8 (" maior (")) + kNameEn[root] + (minor ? "m)" : ")");
        R.keyShort = juce::String (kNameEn[root]) + (minor ? "m" : "");

        const int rel = minor ? (root + 3) % 12 : (root + 9) % 12;
        R.relativeName = T8 (kNamePt[rel]) + (minor ? T8 (" maior (") : T8 (" menor (")) + kNameEn[rel] + (minor ? ")" : "m)");

        static const int maj[7] = { 0, 2, 4, 5, 7, 9, 11 }, mnr[7] = { 0, 2, 3, 5, 7, 8, 10 };
        for (int i = 0; i < 7; ++i)
        {
            if (i) R.scaleNotes << " ";
            R.scaleNotes << T8 (kNamePt[(root + (minor ? mnr[i] : maj[i])) % 12]);
        }
    }
    else
    {
        R.keyName = T8 ("não identificado");
        R.keyShort = "x";
    }

    progress (1.0f);
    R.ok = true;
    return R;
}

bool writeMidiFile (const AnalysisResult& r, const juce::File& file)
{
    const int ppq = 960;
    const double bpm = r.bpm > 0.0 ? r.bpm : 120.0;
    const double ticksPerSec = bpm / 60.0 * ppq;

    juce::MidiMessageSequence track;
    track.addEvent (juce::MidiMessage::tempoMetaEvent ((int) std::lround (60000000.0 / bpm)), 0.0);
    track.addEvent (juce::MidiMessage::timeSignatureMetaEvent (4, 4), 0.0);

    for (const auto& n : r.notes)
    {
        const double on  = std::floor (n.startSec * ticksPerSec + 0.5);
        const double off = std::max (on + 1.0, std::floor ((n.startSec + n.durSec) * ticksPerSec + 0.5));
        track.addEvent (juce::MidiMessage::noteOn (1, n.midi, (juce::uint8) n.velocity), on);
        track.addEvent (juce::MidiMessage::noteOff (1, n.midi, (juce::uint8) 0), off);
    }
    track.sort();
    track.updateMatchedPairs();

    juce::MidiFile mf;
    mf.setTicksPerQuarterNote (ppq);
    mf.addTrack (track);

    file.deleteFile();
    juce::FileOutputStream out (file);
    if (! out.openedOk()) return false;
    return mf.writeTo (out, 1);
}
