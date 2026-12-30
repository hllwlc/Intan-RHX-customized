// 界面各页用到的计算：间隔直方图、自相关、互相关、刺激响应、功率谱。纯函数，不依赖 Qt，回归测试直接调用。
#ifndef APP_ANALYSIS_H
#define APP_ANALYSIS_H

#include <cstdint>
#include <vector>

namespace app {

// 相邻放电间隔直方图：第 i 格为 [i, i+1)×bin_ms，超过 max_ms 的不计。
std::vector<int> isi_histogram(const std::vector<int64_t>& t, double fs, double bin_ms, double max_ms);

// 互相关：以 a 的每次放电为 0 点，数 b 落在 ±window_ms 内的次数，共 2*round(window/bin) 格。
// a、b 都要按时间排好序；same=true 时（自相关）去掉自己和自己。
std::vector<int> correlogram(const std::vector<int64_t>& a, const std::vector<int64_t>& b, double fs,
                             double window_ms, double bin_ms, bool same);

// 刺激响应的分格：触发时刻落在两格的交界上，窗口两头取整格。全通道图和单通道图共用这一个函数。
// 返回第几格，窗口外为 -1。
int response_bin(int64_t since_trigger, double bin_samples, int pre_bins, int post_bins);

struct PeriStimulus {
    std::vector<int> counts;                  // 每格的峰数，所有触发合计
    std::vector<std::vector<float>> trials;   // 每次触发里各峰相对触发的毫秒数
};
// t 已排序。窗口为触发前 pre_bins 格、触发后 post_bins 格。
PeriStimulus peri_stimulus(const std::vector<int64_t>& t, const std::vector<int64_t>& triggers, double fs,
                           int pre_bins, int post_bins, double bin_ms);

// 响应小结。基线取触发前那一段；mask_ms 是刺激后遮挡（伪迹）时长，不参与找峰。
struct ResponseSummary {
    enum class Issue { None, FewTrials, FewBaseline, AllMasked, TooDense };
    Issue issue = Issue::None;
    bool valid = false;         // 触发不少于 5 次、基线格不少于 5 个、触发间隔不小于一格才算
    float baseline_hz = 0.0f;
    float peak_hz = 0.0f;
    float peak_ms = 0.0f;       // 峰值所在格的中点
    // 若刺激毫无作用、放电完全随机，整个窗里碰巧出现这么高一格的概率上限：
    // 给定「基线 + 这一格」的总峰数，这一格占到这么多的二项尾概率 × 参与比较的格数。基线估不准也算在内。
    float chance = 1.0f;
};
// min_spacing_ms：相邻触发的最小间隔。比一格还密时同一个峰会在一格里数好几遍，不给结论。
ResponseSummary summarize_response(const uint32_t* counts, int bins, int trials, int pre_bins, double bin_ms,
                                   double mask_ms, double min_spacing_ms = 1e9);

// Welch 平均周期图（汉宁窗、重叠一半、逐段去均值），返回 nfft/2+1 个点，单位 µV²/Hz。
// nfft 须为 2 的幂；数据不足一段时返回空。
std::vector<float> welch_psd(const std::vector<float>& x, double fs, int nfft);

// 工频占比：50 Hz 及其谐波（到 max_hz）±1 Hz 内的功率 ÷ [low_hz, max_hz] 总功率。
float mains_fraction(const std::vector<float>& psd, double fs, double mains_hz, double low_hz, double max_hz);

}  // namespace app

#endif  // APP_ANALYSIS_H
