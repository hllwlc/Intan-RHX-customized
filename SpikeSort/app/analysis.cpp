#include "analysis.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace app {

std::vector<int> isi_histogram(const std::vector<int64_t>& t, double fs, double bin_ms, double max_ms) {
    std::vector<int> h(std::max(1, static_cast<int>(std::lround(max_ms / bin_ms))), 0);
    for (size_t i = 1; i < t.size(); ++i) {
        const auto b = static_cast<int64_t>((t[i] - t[i - 1]) * 1000.0 / fs / bin_ms);
        if (b >= 0 && b < static_cast<int64_t>(h.size())) ++h[b];
    }
    return h;
}

std::vector<int> correlogram(const std::vector<int64_t>& a, const std::vector<int64_t>& b, double fs,
                             double window_ms, double bin_ms, bool same) {
    const int half = std::max(1, static_cast<int>(std::lround(window_ms / bin_ms)));
    std::vector<int> h(2 * half, 0);
    const double bin = bin_ms * fs / 1000.0, win = half * bin;
    size_t lo = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        while (lo < b.size() && b[lo] < a[i] - win) ++lo;
        for (size_t j = lo; j < b.size() && b[j] < a[i] + win; ++j) {
            if (same && i == j) continue;
            const int k = half + static_cast<int>(std::floor((b[j] - a[i]) / bin));
            if (k >= 0 && k < 2 * half) ++h[k];
        }
    }
    return h;
}

PeriStimulus peri_stimulus(const std::vector<int64_t>& t, const std::vector<int64_t>& triggers, double fs,
                           double pre_ms, double post_ms, double bin_ms) {
    PeriStimulus r;
    r.counts.assign(std::max(1, static_cast<int>(std::lround((pre_ms + post_ms) / bin_ms))), 0);
    r.trials.reserve(triggers.size());
    for (int64_t s : triggers) {
        std::vector<float> row;
        const auto from = static_cast<int64_t>(std::ceil(s - pre_ms * fs / 1000.0));
        for (auto it = std::lower_bound(t.begin(), t.end(), from); it != t.end(); ++it) {
            const double ms = (*it - s) * 1000.0 / fs;
            if (ms >= post_ms) break;
            const int b = static_cast<int>(std::floor((ms + pre_ms) / bin_ms));
            if (b < 0 || b >= static_cast<int>(r.counts.size())) continue;
            ++r.counts[b];
            row.push_back(static_cast<float>(ms));
        }
        r.trials.push_back(std::move(row));
    }
    return r;
}

ResponseSummary summarize_response(const uint32_t* counts, int bins, int trials, double pre_ms, double bin_ms,
                                   double mask_ms) {
    ResponseSummary r;
    const int zero = static_cast<int>(std::lround(pre_ms / bin_ms));
    if (trials < 5 || zero < 5 || bins <= zero) return r;
    const double per_hz = 1000.0 / (bin_ms * trials);  // 每格峰数 → Hz
    double sum = 0.0;
    for (int i = 0; i < zero; ++i) sum += counts[i];
    const double mean = sum / zero;
    int best = -1, compared = 0;
    for (int i = zero; i < bins; ++i) {
        if ((i - zero) * bin_ms < mask_ms) continue;
        ++compared;
        if (best < 0 || counts[i] > counts[best]) best = i;
    }
    if (best < 0) return r;
    r.valid = true;
    r.baseline_hz = static_cast<float>(mean * per_hz);
    r.peak_hz = static_cast<float>(counts[best] * per_hz);
    r.peak_ms = static_cast<float>((best - zero + 0.5) * bin_ms);
    // 基线多算一个峰再求均值，基线很安静时不至于把一两个峰当成响应。
    const double mu = (sum + 1.0) / zero;
    double term = std::exp(-mu), below = 0.0;
    for (uint32_t k = 0; k < counts[best]; ++k) { below += term; term *= mu / (k + 1); }
    double tail = 1.0 - below;
    if (tail < 1e-12) {  // 相减已没有有效数字，直接累加尾部
        tail = 0.0;
        for (uint32_t k = counts[best]; k < counts[best] + 200 && term > 0; ++k) { tail += term; term *= mu / (k + 1); }
    }
    r.chance = static_cast<float>(std::min(1.0, tail * compared));
    return r;
}

namespace {
void fft(std::vector<std::complex<float>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * 3.14159265358979323846 / static_cast<double>(len);
        std::vector<std::complex<float>> w(len / 2);
        for (size_t k = 0; k < len / 2; ++k)
            w[k] = {static_cast<float>(std::cos(ang * k)), static_cast<float>(std::sin(ang * k))};
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w[k];
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
    }
}
}  // namespace

std::vector<float> welch_psd(const std::vector<float>& x, double fs, int nfft) {
    if (nfft < 16 || (nfft & (nfft - 1)) || static_cast<int>(x.size()) < nfft) return {};
    std::vector<float> win(nfft);
    double wss = 0.0;
    for (int i = 0; i < nfft; ++i) {
        win[i] = 0.5f - 0.5f * static_cast<float>(std::cos(2.0 * 3.14159265358979323846 * i / nfft));
        wss += static_cast<double>(win[i]) * win[i];
    }
    std::vector<double> acc(nfft / 2 + 1, 0.0);
    std::vector<std::complex<float>> buf(nfft);
    int segments = 0;
    for (size_t s = 0; s + nfft <= x.size(); s += nfft / 2, ++segments) {
        double mean = 0.0;
        for (int i = 0; i < nfft; ++i) mean += x[s + i];
        mean /= nfft;
        for (int i = 0; i < nfft; ++i) buf[i] = {(x[s + i] - static_cast<float>(mean)) * win[i], 0.0f};
        fft(buf);
        for (int k = 0; k <= nfft / 2; ++k) acc[k] += std::norm(buf[k]);
    }
    std::vector<float> out(acc.size());
    for (size_t k = 0; k < acc.size(); ++k) {
        const double one_sided = (k == 0 || k + 1 == acc.size()) ? 1.0 : 2.0;
        out[k] = static_cast<float>(one_sided * acc[k] / segments / (fs * wss));
    }
    return out;
}

float mains_fraction(const std::vector<float>& psd, double fs, double mains_hz, double low_hz, double max_hz) {
    if (psd.size() < 2 || mains_hz <= 0) return 0.0f;
    const double df = fs / (2.0 * (psd.size() - 1));
    double line = 0.0, all = 0.0;
    for (size_t k = 1; k < psd.size(); ++k) {
        const double f = k * df;
        if (f < low_hz || f > max_hz) continue;
        all += psd[k];
        const double h = std::round(f / mains_hz);
        if (h >= 1 && std::fabs(f - h * mains_hz) <= std::max(1.0, 1.5 * df)) line += psd[k];
    }
    return all > 0 ? static_cast<float>(line / all) : 0.0f;
}

}  // namespace app
