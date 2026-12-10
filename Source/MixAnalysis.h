#pragma once

#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cmath>
#include <vector>
#include "MixMeter.h"

inline juce::String vi (const char* utf8) { return juce::String::fromUTF8 (utf8); }

struct Issue
{
    enum class Severity { error, warn, info, good };
    Severity severity;
    juce::String text;
};

struct BandInfo
{
    const char* shortName;
    float lo, hi;       // Hz
    float targetDb;     // mức năng lượng/octave so với dải Mid (500 Hz - 2 kHz), dB
};

// Chạy trên thread giao diện (~30 lần/giây): FFT, cân bằng dải tần, phát hiện lỗi.
// Các ngưỡng bên dưới là heuristic cho một bản mix pop/EDM/hip-hop "trung tính",
// không phải chân lý. Dùng làm gợi ý, quyết định cuối cùng là tai của bạn.
class MixAnalysis
{
public:
    static constexpr int fftOrder = 12;
    static constexpr int fftSize = 1 << fftOrder;
    static constexpr int numBins = fftSize / 2 + 1;
    static constexpr int numBands = 7;
    static constexpr int midBand = 3;

    static constexpr std::array<BandInfo, numBands> bands { {
        { "Sub",   20.0f,    60.0f,  -5.0f },
        { "Bass",  60.0f,   200.0f,   2.0f },
        { "L-Mid", 200.0f,  500.0f,   1.0f },
        { "Mid",   500.0f, 2000.0f,   0.0f },
        { "H-Mid", 2000.0f, 5000.0f, -3.0f },
        { "Pres",  5000.0f, 10000.0f, -6.0f },
        { "Air",   10000.0f, 20000.0f, -10.0f },
    } };

    MixAnalysis() : fft (fftOrder)
    {
        for (int i = 0; i < fftSize; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) fftSize);

        float sum = 0.0f;
        for (auto w : window) sum += w;
        norm = 2.0f / sum;
    }

    // ---- kết quả để vẽ ----
    std::array<float, numBins> dispMid {}, dispSide {};   // biên độ^2, làm mượt nhanh
    std::array<float, numBands> bandDb {};                // dB năng lượng/octave
    std::array<float, numBands> bandDev {};               // lệch so với mục tiêu (dB)
    bool signalPresent = false;
    float lowSideDb = -100.0f;
    double sampleRate = 44100.0;
    std::vector<Issue> issues;

    void update (const MixMeter& meter)
    {
        const auto r = meter.readings();
        sampleRate = meter.getSampleRate();

        meter.copyLatest (inL.data(), inR.data(), fftSize);

        std::fill (fftL.begin(), fftL.end(), 0.0f);
        std::fill (fftR.begin(), fftR.end(), 0.0f);
        for (int i = 0; i < fftSize; ++i)
        {
            fftL[(size_t) i] = inL[(size_t) i] * window[(size_t) i];
            fftR[(size_t) i] = inR[(size_t) i] * window[(size_t) i];
        }

        fft.performRealOnlyForwardTransform (fftL.data(), true);
        fft.performRealOnlyForwardTransform (fftR.data(), true);

        const float n2 = norm * norm;
        for (int k = 0; k < numBins; ++k)
        {
            const float lr = fftL[(size_t) (2 * k)], li = fftL[(size_t) (2 * k + 1)];
            const float rr = fftR[(size_t) (2 * k)], ri = fftR[(size_t) (2 * k + 1)];
            const float mr = 0.5f * (lr + rr), mi = 0.5f * (li + ri);
            const float sr = 0.5f * (lr - rr), si = 0.5f * (li - ri);
            const float pM = (mr * mr + mi * mi) * n2;
            const float pS = (sr * sr + si * si) * n2;

            auto idx = (size_t) k;
            dispMid[idx] += 0.25f * (pM - dispMid[idx]);
            dispSide[idx] += 0.25f * (pS - dispSide[idx]);
            slowMid[idx] += 0.04f * (pM - slowMid[idx]);
            slowSide[idx] += 0.04f * (pS - slowSide[idx]);
        }

        evaluate (r);
    }

private:
    int binFor (float hz) const { return juce::jlimit (1, numBins - 1, (int) std::lround (hz / (sampleRate / fftSize))); }

    void evaluate (const MixMeter::Readings& r)
    {
        signalPresent = r.shortTerm > -60.0f;

        // Năng lượng từng dải
        for (int b = 0; b < numBands; ++b)
        {
            const int b0 = binFor (bands[(size_t) b].lo);
            const int b1 = std::max (b0 + 1, binFor (bands[(size_t) b].hi));
            double e = 0.0;
            for (int k = b0; k < std::min (b1, numBins); ++k)
                e += slowMid[(size_t) k] + slowSide[(size_t) k];

            const double octaves = std::log2 ((double) bands[(size_t) b].hi / (double) bands[(size_t) b].lo);
            bandDb[(size_t) b] = (float) (10.0 * std::log10 (e / octaves + 1e-12));
        }
        for (int b = 0; b < numBands; ++b)
            bandDev[(size_t) b] = (bandDb[(size_t) b] - bandDb[(size_t) midBand]) - bands[(size_t) b].targetDb;

        // Stereo ở dải trầm (< 150 Hz)
        {
            double m = 0.0, s = 0.0;
            const int top = binFor (150.0f);
            for (int k = 1; k <= top; ++k) { m += slowMid[(size_t) k]; s += slowSide[(size_t) k]; }
            lowSideDb = (float) (10.0 * std::log10 ((s + 1e-12) / (m + 1e-12)));
        }

        issues.clear();

        if (! signalPresent)
        {
            issues.push_back ({ Issue::Severity::info, vi ("Chưa có tín hiệu. Hãy phát bản mix (đặt plugin ở cuối chuỗi master) để bắt đầu phân tích.") });
            return;
        }

        using S = Issue::Severity;
        auto add = [this] (S s, juce::String t) { issues.push_back ({ s, std::move (t) }); };
        auto db1 = [] (float v) { return juce::String (v, 1); };

        // --- Clipping / headroom ---
        if (r.clipCount > 0)
            add (S::error, vi ("Có ") + juce::String (r.clipCount) + vi (" mẫu chạm 0 dBFS (clipping). Hạ gain trước master hoặc hạ ceiling của limiter xuống khoảng -1 dB."));
        else if (r.peakHold > -1.0f)
            add (S::warn, vi ("Peak ") + db1 (r.peakHold) + vi (" dBFS: dễ vượt 0 dB khi xuất MP3/AAC. Nên để ceiling khoảng -1 dBTP."));

        // --- Loudness / dynamics ---
        if (r.integrated > -70.0f)
        {
            if (r.integrated > -9.0f)
                add (S::warn, vi ("Âm lượng tích hợp ") + db1 (r.integrated) + vi (" LUFS: rất to, nền tảng streaming sẽ bị hạ xuống (thường quanh -14 LUFS)."));

            const float plr = r.peakHold - r.integrated;
            if (plr < 7.0f)
                add (S::warn, vi ("Dynamic thấp (PLR ") + db1 (plr) + vi (" dB): bản mix bị nén/limit khá mạnh, kiểm tra compressor trên master hoặc các bus."));
            else if (plr > 20.0f)
                add (S::info, vi ("Dynamic rất rộng (PLR ") + db1 (plr) + vi (" dB): phù hợp nếu bạn còn để headroom cho khâu mastering."));
        }

        // --- Stereo ---
        if (r.correlation < -0.1f)
            add (S::error, vi ("Lệch pha nghiêm trọng (tương quan ") + db1 (r.correlation) + vi ("): khi nghe mono (loa điện thoại, club) sẽ mất tiếng. Kiểm tra stereo widener, polarity, chorus/reverb."));
        else if (r.correlation < 0.3f)
            add (S::warn, vi ("Tương quan L/R thấp (") + db1 (r.correlation) + vi ("): mix rất rộng, nên nghe thử ở chế độ mono."));

        if (std::abs (r.balanceDb) > 1.5f)
            add (S::warn, vi ("Lệch ") + (r.balanceDb > 0 ? vi ("trái") : vi ("phải")) + " " + db1 (std::abs (r.balanceDb)) + vi (" dB: kiểm tra pan các nhạc cụ chính."));

        if (lowSideDb > -12.0f && bandDb[1] > bandDb[midBand] - 12.0f)
            add (S::warn, vi ("Dải trầm (< 150 Hz) có nhiều thông tin stereo: nên đưa kick/bass về mono để tránh loãng ở loa lớn."));

        // --- Cân bằng phổ ---
        if (bandDev[2] > 4.0f)
            add (S::warn, vi ("Dư năng lượng 200–500 Hz (+") + db1 (bandDev[2]) + vi (" dB so với chuẩn): mix dễ bị bùn/đục. Thử cắt 2–3 dB quanh 250–400 Hz trên các track dày."));
        if (bandDev[1] > 5.0f)
            add (S::warn, vi ("Bass 60–200 Hz dư (+") + db1 (bandDev[1]) + vi (" dB): kiểm tra kick và bass có đang chồng nhau không (sidechain hoặc EQ nhường dải)."));
        else if (bandDev[1] < -5.0f)
            add (S::warn, vi ("Bass 60–200 Hz thiếu (") + db1 (bandDev[1]) + vi (" dB): bản mix có thể mỏng khi nghe trên loa lớn."));
        if (bandDev[0] > 6.0f)
            add (S::warn, vi ("Sub 20–60 Hz dư (+") + db1 (bandDev[0]) + vi (" dB): tốn headroom và dễ rung loa. Cân nhắc high-pass quanh 30 Hz."));
        if (bandDev[4] > 4.0f)
            add (S::warn, vi ("Dải 2–5 kHz gắt (+") + db1 (bandDev[4]) + vi (" dB): dễ gây mệt tai, thường do vocal, snare hoặc lead. Thử cắt nhẹ quanh 3–4 kHz."));
        else if (bandDev[4] < -5.0f)
            add (S::info, vi ("Dải 2–5 kHz hơi yếu (") + db1 (bandDev[4]) + vi (" dB): vocal/nhạc cụ có thể thiếu độ rõ."));
        if (bandDev[5] > 5.0f)
            add (S::warn, vi ("Dải 5–10 kHz chói (+") + db1 (bandDev[5]) + vi (" dB): kiểm tra âm 's' của vocal (de-esser) và hi-hat."));
        if (bandDev[5] < -6.0f || bandDev[6] < -6.0f)
            add (S::info, vi ("Phần cao (trên 5 kHz) yếu: mix hơi tối. Có thể thêm high-shelf nhẹ hoặc exciter."));

        bool hasProblem = false;
        for (auto& i : issues)
            if (i.severity == S::error || i.severity == S::warn) hasProblem = true;

        if (! hasProblem)
            add (S::good, vi ("Chưa thấy lỗi rõ rệt theo các ngưỡng hiện tại. Hãy tin tai bạn trước, plugin chỉ là gợi ý."));

        std::stable_sort (issues.begin(), issues.end(), [] (const Issue& a, const Issue& b) { return (int) a.severity < (int) b.severity; });
    }

    juce::dsp::FFT fft;
    std::array<float, fftSize> window {};
    float norm = 1.0f;
    std::array<float, fftSize> inL {}, inR {};
    std::array<float, 2 * fftSize> fftL {}, fftR {};
    std::array<float, numBins> slowMid {}, slowSide {};
};
