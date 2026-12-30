// 线程安全状态仓：连续波形、各通道噪声、分选结果与计数。工作线程写，界面线程读。
// 口径：
//  - 时间一律用样本时钟（不是电脑墙钟），程序追赶积压数据时发放率不会跳。
//  - 「本段」= 上次清除数据 / 更换算法 / 更换聚类数以来；换算法会开新段，新旧单元编号不混计。
//  - 坏道单独标出，不进全局中位数、不进活跃排名。
#ifndef APP_STATE_STORE_H
#define APP_STATE_STORE_H

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "sorter/types.h"

namespace app {

struct LabeledWave {
    std::vector<float> waveform;
    int32_t unit_id = 0;
    std::vector<float> coords;
    int64_t timestamp = 0;
};

// 单通道噪声与幅值统计（最近 12000 点）。阈值、单通道页、全通道页共用这一份。
struct ChannelNoise {
    float mad = 0.0f;
    float sigma = 0.0f;  // 1.4826 × MAD
    float stdev = 0.0f;
    float rms = 0.0f;
    float amp99 = 0.0f;  // |波形| 的 99 分位
    bool valid = false;
};

// Provisional：波形清楚、也没看到短间隔，但放电还少，随机放电本来也不会有几个短间隔，要再等等才能定。
enum class UnitGrade { Insufficient, NearThreshold, Provisional, Multi, Good, BadChannel };

struct UnitEvidence {
    bool bad = false;
    int64_t count = 0;
    float snr = 0.0f;
    float threshold_sigmas = 0.0f;  // |阈值| / σ
    float rate_hz = 0.0f;
    int64_t isi_pairs = 0;
    int64_t isi_short = 0;
};
// 全软件唯一的评定规则；isi_ratio 返回短间隔与随机期望之比，算不出时为 -1。
UnitGrade grade_unit(const UnitEvidence& e, float& isi_ratio);

struct UnitSummary {
    int uid = 0;
    int64_t count = 0;
    float peak_uv = 0.0f;     // 平均波谷
    float snr = 0.0f;         // |平均波谷| / 噪声 σ
    float rate_hz = 0.0f;     // 自该单元首次出现起的平均发放率
    int64_t isi_pairs = 0;
    int64_t isi_short = 0;    // 间隔 < 2 ms 的个数
    float isi_ratio = -1.0f;  // 与同发放率随机放电的期望之比；<0 表示样本不够
    UnitGrade grade = UnitGrade::Insufficient;
};

struct GlobalStats {
    int total_channels = 0;
    int valid_channels = 0;
    int abnormal_channels = 0;
    int sorted_channels = 0;   // 已分出单元的通道
    int units_total = 0;
    int units_good = 0;
    int units_provisional = 0; // 暂定合格：波形清楚，但放电还少
    int64_t total_spikes = 0;
    int64_t good_spikes = 0;   // 好道上的峰数
    float good_rate_hz = 0.0f; // 好道平均发放率（本段）
    float global_noise = 0.0f;
    float global_amplitude = 0.0f;
    float global_rms = 0.0f;
    float global_snr = 0.0f;
    double seconds = 0.0;      // 本段已分选时长
    int segment = 1;
};

// 一次加锁取齐，后台线程用它不会遇到「一半旧通道表、一半新通道表」。
struct ChannelBrief {
    std::string name;
    float rate = 0.0f;
    int units = 0;
    bool bad = false;
};

struct RasterEvent {
    int64_t t = 0;  // 连续样本时钟
    int32_t ch = 0;
    int32_t uid = 0;
};

const char* grade_text(UnitGrade g);

class StateStore {
public:
    explicit StateStore(int num_channels);

    // ---- 写入（工作线程）----
    void set_channels(std::vector<std::string> names, double sample_rate);
    void record_block(const sorter::WaveformBlock& block);
    // block_len：这批峰对应的已分选样本数，用作发放率分母。
    void record_snippets(const std::vector<sorter::SpikeSnippet>& snips, int block_len);
    void set_channel_noise(int ch, const ChannelNoise& n);
    void set_channel_threshold(int ch, float uv);
    void update_bad_channels();
    void begin_segment();  // 换算法：单元计数清零、段号 +1，连续波形与噪声保留
    void clear();          // 清除数据

    // ---- 读取 ----
    int num_channels() const;
    std::vector<ChannelBrief> briefs() const;
    double sample_rate() const;
    std::string channel_name(int ch) const;
    std::vector<std::string> channel_names() const;
    int segment() const;
    int run_index() const;
    int64_t sorted_samples() const;  // 本段已分选样本数（不含丢块）
    int64_t raw_time() const;       // 最近一块末尾的 RHX 时间戳
    int64_t clock_offset() const;  // 连续样本时钟 = RHX 时间戳 + 偏移
    int64_t total_spikes() const;
    GlobalStats compute_stats() const;

    std::vector<float> channel_trace(int ch, int max_points) const;
    ChannelNoise channel_noise(int ch) const;
    float channel_threshold(int ch, float fallback) const;
    bool channel_bad(int ch) const;
    std::vector<char> bad_channels() const;
    float channel_rate(int ch) const;          // 最近 2 秒
    std::vector<float> all_rates() const;
    std::vector<int> all_unit_counts() const;  // 每道已分出的单元数
    int64_t channel_spike_count(int ch) const;
    std::map<int, int64_t> channel_unit_counts(int ch) const;
    std::vector<UnitSummary> unit_summaries(int ch) const;
    std::vector<LabeledWave> channel_detail(int ch, int max_waves) const;
    std::vector<LabeledWave> channel_unit_waveforms(int ch, int uid) const;
    std::vector<LabeledWave> channel_all_unit_waveforms(int ch, int per_unit = kMaxUnitWaves) const;
    // 最近 seconds 秒的事件；t_end 返回窗口右端，t_from 返回实际保留到的最早时刻。
    std::vector<RasterEvent> raster(double seconds, int64_t& t_end, int64_t& t_from) const;

    static constexpr int kNoiseWindow = 12000;

private:
    struct UnitState {
        int64_t count = 0;
        double peak_sum = 0.0;
        int64_t last_t = -1;
        int64_t since = 0;  // 首次出现时本段已分选的样本数
        int64_t isi_pairs = 0;
        int64_t isi_short = 0;
        std::deque<LabeledWave> waves;
    };
    struct ChannelState {
        std::string name;
        std::vector<float> trace;  // 环形缓冲
        size_t head = 0;
        size_t filled = 0;
        ChannelNoise noise;
        float threshold = 0.0f;
        bool has_threshold = false;
        bool bad = false;
        int64_t spikes = 0;
        std::deque<int64_t> recent;  // 最近 2 秒的峰时刻
        std::deque<LabeledWave> detail;
        std::map<int, UnitState> units;
    };

    bool in_range(int ch) const { return ch >= 0 && ch < static_cast<int>(ch_.size()); }
    int64_t now_t() const;             // 当前样本时钟；停数后按墙钟前移，让旧发放率自然归零
    float rate_locked(const ChannelState& c, int64_t now) const;
    UnitSummary summarize(const ChannelState& c, int uid, const UnitState& u) const;
    void reset_counts_locked();
    int detail_cap() const { return ch_.size() > 256 ? 200 : kMaxDetail; }

    mutable std::mutex mtx_;
    std::vector<ChannelState> ch_;
    double fs_ = 30000.0;
    int64_t total_spikes_ = 0;
    int64_t sorted_samples_ = 0;  // 本段已分选样本数（不含丢块）
    int segment_ = 1;
    int run_ = 0;
    bool have_clock_ = false;
    int64_t last_raw_end_ = 0;
    int64_t offset_ = 0;
    int64_t t_end_ = 0;
    int64_t last_wall_ms_ = 0;
    std::deque<RasterEvent> raster_;
    int64_t raster_from_ = 0;  // 早于此刻的事件已被丢弃或不存在
    std::deque<std::pair<int64_t, int>> sorted_;  // 最近 2 秒实际分选过的块（末尾时刻, 样本数）
    int64_t sorted_recent_ = 0;

    static constexpr int kMaxDetail = 600;
    static constexpr int kMaxTrace = 15000;
    static constexpr int kMaxUnitWaves = 30;
    static constexpr double kRasterSeconds = 60.0;
    static constexpr size_t kMaxRaster = 2500000;  // 1024 道平均 40 Hz 可存满 60 秒
};

}  // namespace app

#endif  // APP_STATE_STORE_H
