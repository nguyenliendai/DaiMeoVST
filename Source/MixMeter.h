#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

// Bộ đo chạy trong audio thread: không cấp phát bộ nhớ, không khóa mutex.
// - LUFS theo ITU-R BS.1770 / EBU R128 (momentary, short-term, integrated có gating)
// - Peak, peak hold, đếm mẫu clipping
// - Tương quan pha L/R, cân bằng trái/phải, tỉ lệ năng lượng Side
// - Vòng đệm (ring buffer) L/R để thread giao diện lấy ra phân tích phổ
class MixMeter
{
public:
    static constexpr int ringSize = 16384;
    static constexpr int ringMask = ringSize - 1;
    static constexpr int histBins = 800; // 0.1 LU mỗi bin, từ -70 đến +10 LUFS
    static constexpr float silenceDb = -100.0f;

    struct Readings
    {
        float momentary = silenceDb;
        float shortTerm = silenceDb;
        float integrated = silenceDb;
        float peak = silenceDb;
        float peakHold = silenceDb;
        float correlation = 0.0f;
        float balanceDb = 0.0f;
        float sideFraction = 0.0f;
        int clipCount = 0;
    };

    void prepare (double sampleRate)
    {
        const double fs = sampleRate > 0.0 ? sampleRate : 44100.0;
        sr.store (fs);
        blockLen = std::max (1, (int) std::lround (0.1 * fs));
        corrAlpha = std::exp (-1.0 / fs); // hằng số thời gian ~1 giây
        shelfFilter (fs, kShelf[0]);
        shelfFilter (fs, kShelf[1]);
        highpassFilter (fs, kHigh[0]);
        highpassFilter (fs, kHigh[1]);
        resetState();
    }

    double getSampleRate() const { return sr.load(); }

    // Gọi từ thread giao diện; audio thread sẽ tự reset ở block kế tiếp.
    void requestReset() { resetRequested.store (true); }

    Readings readings() const
    {
        Readings r;
        r.momentary = momentaryOut.load (std::memory_order_relaxed);
        r.shortTerm = shortTermOut.load (std::memory_order_relaxed);
        r.integrated = integratedOut.load (std::memory_order_relaxed);
        r.peak = peakOut.load (std::memory_order_relaxed);
        r.peakHold = peakHoldOut.load (std::memory_order_relaxed);
        r.correlation = corrOut.load (std::memory_order_relaxed);
        r.balanceDb = balanceOut.load (std::memory_order_relaxed);
        r.sideFraction = sideOut.load (std::memory_order_relaxed);
        r.clipCount = clipOut.load (std::memory_order_relaxed);
        return r;
    }

    // Lấy n mẫu gần nhất (n <= ringSize / 2) cho phân tích phổ.
    void copyLatest (float* dstL, float* dstR, int n) const
    {
        const int pos = writePos.load (std::memory_order_acquire);
        for (int i = 0; i < n; ++i)
        {
            const int idx = (pos - n + i) & ringMask;
            dstL[i] = ringL[(size_t) idx];
            dstR[i] = ringR[(size_t) idx];
        }
    }

    void process (const float* l, const float* r, int n) noexcept
    {
        if (resetRequested.exchange (false))
            resetState();

        float blockPeak = 0.0f;
        int clips = 0;
        int wp = writePos.load (std::memory_order_relaxed);

        for (int i = 0; i < n; ++i)
        {
            const float a = l[i];
            const float b = r[i];

            const float pk = std::max (std::abs (a), std::abs (b));
            blockPeak = std::max (blockPeak, pk);
            if (pk >= 0.9999f)
                ++clips;

            ringL[(size_t) wp] = a;
            ringR[(size_t) wp] = b;
            wp = (wp + 1) & ringMask;

            const double da = a, db = b;
            const double k = 1.0 - corrAlpha;
            sumLL = corrAlpha * sumLL + k * da * da;
            sumRR = corrAlpha * sumRR + k * db * db;
            sumLR = corrAlpha * sumLR + k * da * db;

            const double m = 0.5 * (da + db);
            const double s = 0.5 * (da - db);
            sumMM = corrAlpha * sumMM + k * m * m;
            sumSS = corrAlpha * sumSS + k * s * s;

            const double ka = kWeight (0, da);
            const double kb = kWeight (1, db);
            blockSum += ka * ka + kb * kb;

            if (++blockCount >= blockLen)
            {
                handleBlock (blockSum / (double) blockCount);
                blockSum = 0.0;
                blockCount = 0;
            }
        }

        writePos.store (wp, std::memory_order_release);

        // Peak
        const float peakDb = toDb (blockPeak);
        peakOut.store (peakDb, std::memory_order_relaxed);
        if (blockPeak > peakHoldLin)
        {
            peakHoldLin = blockPeak;
            peakHoldOut.store (peakDb, std::memory_order_relaxed);
        }
        if (clips > 0)
            clipOut.store (clipOut.load (std::memory_order_relaxed) + clips, std::memory_order_relaxed);

        // Stereo
        const double denom = sumLL * sumRR;
        const float corr = denom > 1e-14 ? (float) std::max (-1.0, std::min (1.0, sumLR / std::sqrt (denom))) : 0.0f;
        corrOut.store (corr, std::memory_order_relaxed);
        balanceOut.store ((float) (10.0 * std::log10 ((sumLL + 1e-12) / (sumRR + 1e-12))), std::memory_order_relaxed);
        sideOut.store ((float) (sumSS / (sumMM + sumSS + 1e-20)), std::memory_order_relaxed);
    }

private:
    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;

        inline double process (double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void clear() { z1 = z2 = 0.0; }
    };

    static constexpr double kPi = 3.14159265358979323846;

    // Stage 1: high-shelf (đầu người), hệ số theo libebur128
    static void shelfFilter (double fs, Biquad& f)
    {
        const double f0 = 1681.974450955533;
        const double G = 3.999843853973347;
        const double Q = 0.7071752369554196;
        const double K = std::tan (kPi * f0 / fs);
        const double Vh = std::pow (10.0, G / 20.0);
        const double Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        f.b0 = (Vh + Vb * K / Q + K * K) / a0;
        f.b1 = 2.0 * (K * K - Vh) / a0;
        f.b2 = (Vh - Vb * K / Q + K * K) / a0;
        f.a1 = 2.0 * (K * K - 1.0) / a0;
        f.a2 = (1.0 - K / Q + K * K) / a0;
    }

    // Stage 2: high-pass RLB
    static void highpassFilter (double fs, Biquad& f)
    {
        const double f0 = 38.13547087602444;
        const double Q = 0.5003270373238773;
        const double K = std::tan (kPi * f0 / fs);
        const double a0 = 1.0 + K / Q + K * K;
        f.b0 = 1.0;
        f.b1 = -2.0;
        f.b2 = 1.0;
        f.a1 = 2.0 * (K * K - 1.0) / a0;
        f.a2 = (1.0 - K / Q + K * K) / a0;
    }

    inline double kWeight (int ch, double x) noexcept { return kHigh[ch].process (kShelf[ch].process (x)); }

    static float toDb (float lin) { return lin > 1e-6f ? 20.0f * std::log10 (lin) : silenceDb; }
    static double loudness (double meanSquare) { return meanSquare > 1e-10 ? -0.691 + 10.0 * std::log10 (meanSquare) : -100.0; }

    void resetState()
    {
        for (auto& f : kShelf) f.clear();
        for (auto& f : kHigh) f.clear();
        blockSum = 0.0;
        blockCount = 0;
        blocksSeen = 0;
        blockHead = 0;
        blockEnergy.fill (0.0);
        histCount.fill (0);
        histEnergy.fill (0.0);
        sumLL = sumRR = sumLR = sumMM = sumSS = 0.0;
        peakHoldLin = 0.0f;

        momentaryOut.store (silenceDb);
        shortTermOut.store (silenceDb);
        integratedOut.store (silenceDb);
        peakOut.store (silenceDb);
        peakHoldOut.store (silenceDb);
        corrOut.store (0.0f);
        balanceOut.store (0.0f);
        sideOut.store (0.0f);
        clipOut.store (0);
    }

    // Mỗi 100 ms: cập nhật momentary (400 ms), short-term (3 s), integrated (gating)
    void handleBlock (double meanSquare) noexcept
    {
        blockEnergy[(size_t) blockHead] = meanSquare;
        blockHead = (blockHead + 1) % shortBlocks;
        ++blocksSeen;

        auto averageLast = [this] (int count)
        {
            const int c = std::min (count, std::min (blocksSeen, shortBlocks));
            double sum = 0.0;
            for (int i = 1; i <= c; ++i)
                sum += blockEnergy[(size_t) ((blockHead - i + shortBlocks) % shortBlocks)];
            return sum / (double) std::max (1, c);
        };

        const double e400 = averageLast (4);
        const double e3s = averageLast (shortBlocks);

        momentaryOut.store ((float) loudness (e400), std::memory_order_relaxed);
        shortTermOut.store ((float) loudness (e3s), std::memory_order_relaxed);

        if (blocksSeen >= 4)
        {
            const double l = loudness (e400);
            if (l >= -70.0)
            {
                const int bin = std::min (histBins - 1, (int) ((l + 70.0) * 10.0));
                ++histCount[(size_t) bin];
                histEnergy[(size_t) bin] += e400;
            }
            updateIntegrated();
        }
    }

    void updateIntegrated() noexcept
    {
        double totalE = 0.0;
        std::uint64_t totalN = 0;
        for (int i = 0; i < histBins; ++i)
        {
            totalE += histEnergy[(size_t) i];
            totalN += histCount[(size_t) i];
        }

        if (totalN == 0)
        {
            integratedOut.store (silenceDb, std::memory_order_relaxed);
            return;
        }

        const double relGate = loudness (totalE / (double) totalN) - 10.0;
        const int start = std::max (0, (int) std::ceil ((relGate + 70.0) * 10.0));

        double e = 0.0;
        std::uint64_t n = 0;
        for (int i = start; i < histBins; ++i)
        {
            e += histEnergy[(size_t) i];
            n += histCount[(size_t) i];
        }

        integratedOut.store (n > 0 ? (float) loudness (e / (double) n) : silenceDb, std::memory_order_relaxed);
    }

    static constexpr int shortBlocks = 30;

    std::atomic<double> sr { 44100.0 };
    int blockLen = 4410;
    double corrAlpha = 0.99997;

    std::array<Biquad, 2> kShelf, kHigh;

    double blockSum = 0.0;
    int blockCount = 0;
    int blocksSeen = 0;
    int blockHead = 0;
    std::array<double, shortBlocks> blockEnergy {};
    std::array<std::uint32_t, histBins> histCount {};
    std::array<double, histBins> histEnergy {};

    double sumLL = 0.0, sumRR = 0.0, sumLR = 0.0, sumMM = 0.0, sumSS = 0.0;
    float peakHoldLin = 0.0f;

    std::array<float, ringSize> ringL {}, ringR {};
    std::atomic<int> writePos { 0 };
    std::atomic<bool> resetRequested { false };

    std::atomic<float> momentaryOut { silenceDb }, shortTermOut { silenceDb }, integratedOut { silenceDb };
    std::atomic<float> peakOut { silenceDb }, peakHoldOut { silenceDb };
    std::atomic<float> corrOut { 0.0f }, balanceOut { 0.0f }, sideOut { 0.0f };
    std::atomic<int> clipOut { 0 };
};
