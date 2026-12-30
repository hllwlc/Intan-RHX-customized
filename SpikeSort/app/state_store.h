// 线程安全状态仓：连续波形、各通道噪声、分选结果与计数。工作线程写，界面线程读。
// 口径：
//  - 时间一律用样本时钟（不是电脑墙钟），程序追赶积压数据时发放率不会跳。
//  - 「本段」= 上次清除数据 / 更换算法 / 更换聚类数以来；换算法会开新段，新旧单元编号不混计。
//  - 坏道单独标出，不进全局中位数、不进活跃排名。
#ifndef APP_STATE_STORE_H
#define APP_STATE_STORE_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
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
    float isi_expected = 0.0f; // 同发放率的随机放电大约会有几个短间隔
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
    float global_snr = 0.0f;   // 好道上各单元信噪比（|平均波谷| ÷ 噪声 σ）的中位数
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

// 单通道放电历史里的一条，供自相关、漂移和刺激响应计算。
struct SpikeMark {
    int64_t t = 0;
    float peak_uv = 0.0f;
    int32_t uid = 0;
    int32_t span = 0;  // 第几段连续数据；丢块或重新采集后加一
};
// 算间隔、自相关时用的时刻：不同段之间拉开一大截，跨断点的两次放电不会被当成相邻。
inline int64_t apart(const SpikeMark& m, double fs) { return m.t + m.span * static_cast<int64_t>(60 * fs); }

// 总览页每帧要的全部通道状态，一次加锁取齐。
struct LiveChannel {
    float rate = 0.0f;
    int units = 0;
    bool bad = false;
    bool measured = false;     // 已有噪声估计
    int64_t last_t = -1;       // 最近一次放电
    int64_t last_unit_t = -1;  // 最近一次归到单元里的放电
    float sigma = 0.0f;
    float amp99 = 0.0f;
};
struct LiveFrame {
    int64_t t_end = 0;
    double fs = 30000.0;
    std::vector<LiveChannel> ch;
};
// 界面上写成数字的都从这一份取，约 0.4 秒更新一次：同一屏的几处不会各写各的。
struct Numbers {
    uint64_t version = 0;
    GlobalStats stats;
    LiveFrame live;
};

// 示波条一帧：同一时刻的波形和峰，避免两次加锁之间错开。
struct ScopeData {
    std::vector<float> trace;       // 末尾对应 t_end
    int64_t t_end = 0;
    double fs = 30000.0;
    std::vector<SpikeMark> marks;   // 落在波形范围内的峰
    float threshold = 0.0f;
    bool has_threshold = false;
};

// 数字输入某一路的概况。
struct TriggerLine {
    int line = 0;              // 0–15，界面上显示为 DIN-1 … DIN-16
    int64_t rising = 0;        // 本次打开窗口以来的上升沿数
    double hz = 0.0;           // 最近 20 个上升沿的平均频率
    int64_t last_t = -1;
};

// 刺激响应的统计条件；line < 0 表示不统计。
struct ResponseConfig {
    int line = -1;
    bool rising = true;
    double pre_ms = 50.0;
    double post_ms = 200.0;
    double bin_ms = 2.0;
    double min_gap_ms = 20.0;  // 距上一次有效触发不足这么久的不算（串刺激只取第一个脉冲）
    // 触发时刻总落在两格交界上，窗口两头取整格；所有图和统计都用这两个格数。
    int pre_bins() const { return static_cast<int>(pre_ms / bin_ms + 1e-9); }
    int post_bins() const { return static_cast<int>(post_ms / bin_ms + 1e-9); }
    double from_ms() const { return -pre_bins() * bin_ms; }
    double to_ms() const { return post_bins() * bin_ms; }
    bool operator==(const ResponseConfig& o) const {
        return line == o.line && rising == o.rising && pre_ms == o.pre_ms && post_ms == o.post_ms &&
               bin_ms == o.bin_ms && min_gap_ms == o.min_gap_ms;
    }
};
struct ResponseResult {
    ResponseConfig cfg;
    int channels = 0;
    int bins = 0;
    std::vector<uint32_t> counts;   // (C*B,) 行优先，只含窗口完整的触发
    std::vector<int64_t> trials;    // 计入统计的触发时刻
    int skipped = 0;                // 窗口跨了断点、没有计入的触发
    int backlog = 0;                // 换条件后正在回算、还没轮到的旧触发
};

const char* grade_text(UnitGrade g);

// 状态仓的全部数据。单独成一个结构，冻结画面时可以整体复制一份。
struct StoreData {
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
        size_t solid = 0;          // 最近一次断点之后的点数，画波形只画这一段
        ChannelNoise noise;
        float threshold = 0.0f;
        bool has_threshold = false;
        bool bad = false;
        int64_t spikes = 0;
        std::deque<int64_t> recent;  // 最近 2 秒的峰时刻
        std::deque<LabeledWave> detail;
        std::deque<SpikeMark> history;
        int64_t last_spike = -1, last_unit_spike = -1;
        std::map<int, UnitState> units;
    };

    std::vector<ChannelState> ch_;
    double fs_ = 30000.0;
    int64_t total_spikes_ = 0;
    int64_t sorted_samples_ = 0;  // 本段已分选样本数（不含丢块）
    int segment_ = 1;
    int run_ = 0;
    int span_ = 0;
    bool have_clock_ = false;
    int64_t last_raw_end_ = 0;
    int64_t offset_ = 0;
    int64_t t_end_ = 0;
    int64_t last_wall_ms_ = 0;
    std::deque<RasterEvent> raster_;
    int64_t raster_from_ = 0;  // 早于此刻的事件已被丢弃或不存在
    std::deque<std::pair<int64_t, int>> sorted_;  // 最近 2 秒实际分选过的块（末尾时刻, 样本数）
    int64_t sorted_recent_ = 0;
    uint64_t raster_seq_ = 0;  // 已写入 raster_ 的事件总数（含已丢弃的），增量读取用

    // 群体发放：每格 20 ms 的好道峰数；各道发放历史：每格 0.5 s。都是环形缓冲。
    std::vector<uint32_t> pop_;
    std::vector<uint16_t> rate_hist_;  // (C*kHistCols,)
    std::vector<int32_t> hist_cover_;  // 每格实际分选过的样本数；没有数据和没有放电是两回事
    int64_t pop_bin_ = -1;             // 已推进到的最新一格
    int64_t hist_bin_ = -1;
    int64_t hist_from_ = 0;            // 最早有数据的一格

    // 数字输入边沿。
    struct Edges { std::deque<int64_t> up, down; int64_t up_total = 0; };
    std::array<Edges, 16> edges_;
    uint16_t din_prev_ = 0;
    bool din_valid_ = false;
    int64_t cover_from_ = 0;           // 最近一段没有断点的数据从何时开始

    ResponseResult resp_;
    std::deque<int64_t> resp_pending_; // 已到、窗口还没走完的触发
    std::deque<int64_t> resp_backlog_; // 换条件后等着回算的旧触发，界面每次刷新算一小批
    int64_t resp_last_ = -1;
    int64_t resp_since_ = 0;           // 当前条件从何时开始生效
    int64_t resp_from_ = 0;            // 点过「重新累计」的时刻，更早的触发不再算进来

    std::vector<float> wide_;          // 关注通道的宽带波形，环形
    size_t wide_head_ = 0, wide_filled_ = 0;
    int64_t wide_end_ = 0;            // 最后一点之后的时刻，和 t_end_ 同一把尺
    int32_t wide_ch_ = -1;
    bool frozen_ = false;              // 画面冻结用的副本：时钟不再前移
};

class StateStore : private StoreData {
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
    int span_index() const;          // 第几段连续数据，丢块或重新采集后加一
    int64_t sorted_samples() const;  // 本段已分选样本数（不含丢块）
    int64_t raw_time() const;       // 最近一块末尾的 RHX 时间戳
    int64_t clock_offset() const;  // 连续样本时钟 = RHX 时间戳 + 偏移
    int64_t total_spikes() const;
    GlobalStats compute_stats() const;
    std::shared_ptr<const Numbers> numbers() const;  // 超过 0.4 秒才重算；version 变了才需要改界面上的字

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
    // 复制一份停在此刻的状态仓，给「冻结画面」用；原来的照常接收数据。
    std::shared_ptr<StateStore> freeze() const;
    bool frozen() const { return frozen_; }

    LiveFrame live() const;
    int64_t now() const;                       // 连续样本时钟
    std::vector<SpikeMark> channel_history(int ch) const;
    ScopeData scope(int ch, int max_points) const;
    // cursor 传 0 开始；返回上次之后的新事件，并把 cursor 推到最新。
    std::vector<RasterEvent> events_since(uint64_t& cursor, int64_t& t_end) const;
    // 最近 bins 格（每格 kPopBinS）的好道峰数，末尾是最新的完整一格；end_bin 是它的编号。
    std::vector<uint32_t> population(int bins, int64_t& end_bin) const;
    // 各道发放率历史（Hz），行优先 (C*cols)，列从旧到新，每列 kHistBinS 秒；没有数据（丢块、没采集）的格为 -1。
    std::vector<float> rate_history(int cols) const;

    std::vector<TriggerLine> trigger_lines() const;  // 只列出现过边沿的数字输入
    std::vector<int64_t> trigger_times(int line, bool rising, int64_t from) const;
    void set_response(const ResponseConfig& cfg);    // 条件变了会用保留的最近 60 秒重算，排队等 work_response
    void work_response(double budget_ms);            // 回算排着队的旧触发，用完时限就返回；界面线程调用，不长时间占锁
    void restart_response();                         // 从现在开始重新累计
    ResponseConfig response_config() const;
    ResponseResult response() const;

    // 关注通道的宽带波形，截止到 t_end（负数 = 最新）。存得不够长时返回较短的一段；t_end 已经被冲掉时返回空。
    std::vector<float> wide_trace(int& ch, int max_points, int64_t t_end = -1) const;

    // 最近 seconds 秒的事件；t_end 返回窗口右端，t_from 返回实际保留到的最早时刻。
    std::vector<RasterEvent> raster(double seconds, int64_t& t_end, int64_t& t_from) const;

    static constexpr int kNoiseWindow = 12000;
    static constexpr double kPopBinS = 0.02;
    static constexpr double kHistBinS = 0.5;
    static constexpr int kPopBins = 3200;    // 64 秒
    static constexpr int kHistCols = 640;    // 约 5 分钟

private:
    bool in_range(int ch) const { return ch >= 0 && ch < static_cast<int>(ch_.size()); }
    int64_t now_t() const;             // 当前样本时钟；停数后按墙钟前移，让旧发放率自然归零
    float rate_locked(const ChannelState& c, int64_t now) const;
    UnitSummary summarize(const ChannelState& c, int uid, const UnitState& u) const;
    void reset_counts_locked();
    void advance_bins_locked();
    void record_digital_locked(const sorter::WaveformBlock& b, int64_t t0);
    void break_coverage_locked();
    GlobalStats stats_locked() const;
    LiveFrame live_locked() const;
    void add_trigger_locked(int64_t t);
    void settle_response_locked();
    void add_trial_locked(int64_t t);
    void reset_response_locked();
    int detail_cap() const { return ch_.size() > 256 ? 200 : kMaxDetail; }

    mutable std::mutex mtx_;
    mutable std::mutex numbers_mtx_;
    mutable std::shared_ptr<const Numbers> numbers_;
    mutable int64_t numbers_ms_ = 0;
    mutable std::atomic<bool> numbers_stale_{false};  // 刚清过数据，下次来取必须重算

    static constexpr int kMaxDetail = 600;
    static constexpr int kMaxTrace = 15000;
    static constexpr int kMaxUnitWaves = 30;
    static constexpr int kMaxHistory = 4096;
    static constexpr int kMaxEdges = 4000;
    static constexpr int kWideSamples = 1 << 20;  // 30 kHz 下约 35 秒，够时频图回填 30 秒
    static constexpr double kRasterSeconds = 60.0;
    static constexpr size_t kMaxRaster = 2500000;  // 1024 道平均 40 Hz 可存满 60 秒
};

}  // namespace app

#endif  // APP_STATE_STORE_H
