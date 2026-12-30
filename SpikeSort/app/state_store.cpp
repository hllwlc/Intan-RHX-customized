#include "state_store.h"

#include <chrono>
#include <cmath>

namespace app {

namespace {
constexpr double kRateWindowS = 2.0;
constexpr double kIsiS = 0.002;       // 2 ms 内算短间隔
constexpr double kDeadS = 0.001;      // 检波器自身 1 ms 内不会再触发
constexpr int64_t kMinUnitSpikes = 50;

int64_t wall_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

float median_of(std::vector<float>& v) {
    if (v.empty()) return 0.0f;
    const size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + mid, v.end());
    const float hi = v[mid];
    if (v.size() % 2) return hi;
    return 0.5f * (hi + *std::max_element(v.begin(), v.begin() + mid));
}
}  // namespace

const char* grade_text(UnitGrade g) {
    switch (g) {
    case UnitGrade::Insufficient: return "样本不足";
    case UnitGrade::NearThreshold: return "贴近阈值，疑似噪声";
    case UnitGrade::Provisional: return "暂定合格（放电还少）";
    case UnitGrade::Multi: return "可能混了多个细胞";
    case UnitGrade::Good: return "合格";
    case UnitGrade::BadChannel: return "坏道";
    }
    return "";
}

UnitGrade grade_unit(const UnitEvidence& e, float& isi_ratio) {
    isi_ratio = -1.0f;
    // 检波器死区（1 ms）内本就不会触发，随机期望只算 1–2 ms 这一段。
    const double chance = std::exp(-e.rate_hz * kDeadS) - std::exp(-e.rate_hz * kIsiS);
    const double expected = e.isi_pairs * chance;
    if (expected > 0) isi_ratio = static_cast<float>(e.isi_short / expected);
    if (e.bad) return UnitGrade::BadChannel;
    if (e.count < kMinUnitSpikes) return UnitGrade::Insufficient;
    if (e.snr < e.threshold_sigmas + 0.6f) return UnitGrade::NearThreshold;
    if (e.snr < 4.0f) return UnitGrade::Multi;
    // 随机放电预计还不到 3 个短间隔时，「没看到短间隔」不算证据。
    if (expected < 3.0) return e.isi_short >= 3 ? UnitGrade::Multi : UnitGrade::Provisional;
    return isi_ratio > 0.5f ? UnitGrade::Multi : UnitGrade::Good;
}

StateStore::StateStore(int num_channels) {
    std::vector<std::string> names;
    for (int i = 0; i < num_channels; ++i) names.push_back("CH" + std::to_string(i));
    set_channels(std::move(names), fs_);
}

void StateStore::set_channels(std::vector<std::string> names, double sample_rate) {
    std::lock_guard<std::mutex> lk(mtx_);
    ch_.assign(names.size(), ChannelState{});
    for (size_t i = 0; i < names.size(); ++i) {
        ch_[i].name = std::move(names[i]);
        ch_[i].trace.assign(kMaxTrace, 0.0f);
    }
    if (sample_rate > 0) fs_ = sample_rate;
    have_clock_ = false;
    offset_ = t_end_ = last_raw_end_ = 0;
    run_ = 0;
    segment_ = 1;
    reset_counts_locked();
}

void StateStore::reset_counts_locked() {
    for (auto& c : ch_) {
        c.spikes = 0;
        c.recent.clear();
        c.detail.clear();
        c.units.clear();
    }
    raster_.clear();
    raster_from_ = t_end_;
    sorted_.clear();
    sorted_recent_ = 0;
    total_spikes_ = 0;
    sorted_samples_ = 0;
}

void StateStore::begin_segment() {
    std::lock_guard<std::mutex> lk(mtx_);
    reset_counts_locked();
    ++segment_;
}

void StateStore::clear() {
    std::lock_guard<std::mutex> lk(mtx_);
    reset_counts_locked();
    for (auto& c : ch_) {
        c.head = c.filled = 0;
        c.noise = ChannelNoise{};
        c.has_threshold = false;
        c.bad = false;
    }
    ++segment_;
}

void StateStore::record_block(const sorter::WaveformBlock& b) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!have_clock_ || b.timestamp_start != last_raw_end_) {
        const bool forward_gap = have_clock_ && b.timestamp_start > last_raw_end_ &&
                                 b.timestamp_start - last_raw_end_ < static_cast<int64_t>(60 * fs_);
        // 前向小缺口：时钟照常前进；重新开始采集（时间戳归零）：接在上一轮后面。
        if (!forward_gap) {
            offset_ = t_end_ - b.timestamp_start;
            ++run_;
        }
        for (auto& c : ch_)
            for (auto& u : c.units) u.second.last_t = -1;  // 间隔统计不跨缺口
        have_clock_ = true;
    }
    last_raw_end_ = b.timestamp_start + b.block_len;
    t_end_ = last_raw_end_ + offset_;
    last_wall_ms_ = wall_ms();
    for (int r = 0; r < b.num_channels; ++r) {
        const int ch = b.channel_indices[r];
        if (!in_range(ch)) continue;
        auto& c = ch_[ch];
        const float* src = b.row(r);
        for (int i = 0; i < b.block_len; ++i) {
            c.trace[c.head] = src[i];
            if (++c.head == c.trace.size()) c.head = 0;
        }
        c.filled = std::min(c.trace.size(), c.filled + b.block_len);
    }
}

void StateStore::record_snippets(const std::vector<sorter::SpikeSnippet>& snips, int block_len) {
    std::lock_guard<std::mutex> lk(mtx_);
    sorted_samples_ += block_len;
    sorted_.emplace_back(t_end_, block_len);
    sorted_recent_ += block_len;
    while (!sorted_.empty() && sorted_.front().first <= t_end_ - static_cast<int64_t>(kRateWindowS * fs_)) {
        sorted_recent_ -= sorted_.front().second;
        sorted_.pop_front();
    }
    const int64_t short_isi = static_cast<int64_t>(kIsiS * fs_);
    const int64_t window = static_cast<int64_t>(kRateWindowS * fs_);
    for (const auto& s : snips) {
        if (!in_range(s.channel_index)) continue;
        auto& c = ch_[s.channel_index];
        const int64_t t = s.timestamp + offset_;
        ++total_spikes_;
        ++c.spikes;
        c.recent.push_back(t);
        while (!c.recent.empty() && c.recent.front() <= t - window) c.recent.pop_front();

        auto& u = c.units[s.unit_id];
        if (u.count == 0) u.since = s.unit_id > 0 ? sorted_samples_ : 0;
        ++u.count;
        if (!s.waveform_uv.empty())
            u.peak_sum += *std::min_element(s.waveform_uv.begin(), s.waveform_uv.end());
        if (u.last_t >= 0 && t > u.last_t) {
            ++u.isi_pairs;
            if (t - u.last_t < short_isi) ++u.isi_short;
        }
        u.last_t = t;

        LabeledWave lw;
        lw.waveform = s.waveform_uv;
        lw.unit_id = s.unit_id;
        lw.coords = s.feature_coords;
        lw.timestamp = s.timestamp;
        u.waves.push_back(lw);
        if (static_cast<int>(u.waves.size()) > kMaxUnitWaves) u.waves.pop_front();
        c.detail.push_back(std::move(lw));
        if (static_cast<int>(c.detail.size()) > detail_cap()) c.detail.pop_front();
        raster_.push_back({t, s.channel_index, s.unit_id});
    }
    const int64_t oldest = t_end_ - static_cast<int64_t>(kRasterSeconds * fs_);
    while (!raster_.empty() && (raster_.front().t < oldest || raster_.size() > kMaxRaster)) {
        raster_from_ = std::max(raster_from_, raster_.front().t);
        raster_.pop_front();
    }
}

void StateStore::set_channel_noise(int ch, const ChannelNoise& n) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (in_range(ch)) ch_[ch].noise = n;
}

void StateStore::set_channel_threshold(int ch, float uv) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_range(ch)) return;
    ch_[ch].threshold = uv;
    ch_[ch].has_threshold = true;
}

// 坏道：噪声超过参考值 3 倍；或低于参考值 1/4 且小于 3 µV（好电极到不了这么低）；或基本为 0（没有信号）。
// 参考值平时就是中位数。一半以上的通道松掉乱跳时，中位数会偏到坏道那边，好道反被判坏、坏道反而放过；
// 这时中位数高得不像神经信号（> 60 µV），而且远高于下四分位数，就改用下四分位数。
// 噪声小于 3 µV 的（没接电极的输入）不参与定参考值，除非剩下的通道不到四分之一。
void StateStore::update_bad_channels() {
    constexpr float kMinGoodSigmaUv = 3.0f, kMaxGoodSigmaUv = 60.0f;
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<float> all, live;
    for (const auto& c : ch_) {
        if (!c.noise.valid || c.noise.sigma <= 1e-6f) continue;
        all.push_back(c.noise.sigma);
        if (c.noise.sigma >= kMinGoodSigmaUv) live.push_back(c.noise.sigma);
    }
    const bool comparable = all.size() >= 2;
    std::vector<float>& s = 4 * live.size() < all.size() ? all : live;
    std::sort(s.begin(), s.end());
    const float quarter = s.empty() ? 0.0f : s[(s.size() - 1) / 4];
    float ref = median_of(s);
    if (ref > kMaxGoodSigmaUv && ref > 3.0f * quarter) ref = quarter;
    for (auto& c : ch_) {
        if (!c.noise.valid) { c.bad = false; continue; }
        const float x = c.noise.sigma;
        c.bad = x <= 1e-6f || (comparable && (x > 3.0f * ref || (x < 0.25f * ref && x < kMinGoodSigmaUv)));
    }
}

int StateStore::num_channels() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return static_cast<int>(ch_.size());
}
double StateStore::sample_rate() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return fs_;
}
std::string StateStore::channel_name(int ch) const {
    std::lock_guard<std::mutex> lk(mtx_);
    return in_range(ch) ? ch_[ch].name : std::string();
}
std::vector<std::string> StateStore::channel_names() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<std::string> out;
    for (const auto& c : ch_) out.push_back(c.name);
    return out;
}
int StateStore::segment() const { std::lock_guard<std::mutex> lk(mtx_); return segment_; }
int StateStore::run_index() const { std::lock_guard<std::mutex> lk(mtx_); return run_; }
int64_t StateStore::sorted_samples() const { std::lock_guard<std::mutex> lk(mtx_); return sorted_samples_; }
int64_t StateStore::raw_time() const { std::lock_guard<std::mutex> lk(mtx_); return last_raw_end_; }
int64_t StateStore::clock_offset() const { std::lock_guard<std::mutex> lk(mtx_); return offset_; }
int64_t StateStore::total_spikes() const { std::lock_guard<std::mutex> lk(mtx_); return total_spikes_; }

int64_t StateStore::now_t() const {
    if (!have_clock_) return 0;
    const int64_t idle = std::max<int64_t>(0, wall_ms() - last_wall_ms_ - 300);
    return t_end_ + static_cast<int64_t>(idle * fs_ / 1000.0);
}

float StateStore::rate_locked(const ChannelState& c, int64_t now) const {
    const int64_t from = now - static_cast<int64_t>(kRateWindowS * fs_);
    const auto first = std::upper_bound(c.recent.begin(), c.recent.end(), from);
    const double n = static_cast<double>(c.recent.end() - first);
    // 分母是窗口内真正分选过的时长：开头不足 2 秒、中间丢了块都不会把发放率压低。
    const double have = (sorted_recent_ + (now - t_end_)) / fs_;
    return static_cast<float>(n / std::clamp(have, 0.25, kRateWindowS));
}

float StateStore::channel_rate(int ch) const {
    std::lock_guard<std::mutex> lk(mtx_);
    return in_range(ch) ? rate_locked(ch_[ch], now_t()) : 0.0f;
}

std::vector<float> StateStore::all_rates() const {
    std::lock_guard<std::mutex> lk(mtx_);
    const int64_t now = now_t();
    std::vector<float> out;
    out.reserve(ch_.size());
    for (const auto& c : ch_) out.push_back(rate_locked(c, now));
    return out;
}

std::vector<int> StateStore::all_unit_counts() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<int> out;
    out.reserve(ch_.size());
    for (const auto& c : ch_) {
        int n = 0;
        for (const auto& u : c.units) n += u.first > 0;
        out.push_back(n);
    }
    return out;
}

std::vector<ChannelBrief> StateStore::briefs() const {
    std::lock_guard<std::mutex> lk(mtx_);
    const int64_t now = now_t();
    std::vector<ChannelBrief> out;
    out.reserve(ch_.size());
    for (const auto& c : ch_) {
        int n = 0;
        for (const auto& u : c.units) n += u.first > 0;
        out.push_back({c.name, rate_locked(c, now), n, c.bad});
    }
    return out;
}

std::vector<char> StateStore::bad_channels() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<char> out;
    for (const auto& c : ch_) out.push_back(c.bad);
    return out;
}

bool StateStore::channel_bad(int ch) const {
    std::lock_guard<std::mutex> lk(mtx_);
    return in_range(ch) && ch_[ch].bad;
}

ChannelNoise StateStore::channel_noise(int ch) const {
    std::lock_guard<std::mutex> lk(mtx_);
    return in_range(ch) ? ch_[ch].noise : ChannelNoise{};
}

float StateStore::channel_threshold(int ch, float fallback) const {
    std::lock_guard<std::mutex> lk(mtx_);
    return in_range(ch) && ch_[ch].has_threshold ? ch_[ch].threshold : fallback;
}

int64_t StateStore::channel_spike_count(int ch) const {
    std::lock_guard<std::mutex> lk(mtx_);
    return in_range(ch) ? ch_[ch].spikes : 0;
}

std::map<int, int64_t> StateStore::channel_unit_counts(int ch) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::map<int, int64_t> out;
    if (in_range(ch))
        for (const auto& u : ch_[ch].units) out[u.first] = u.second.count;
    return out;
}

UnitSummary StateStore::summarize(const ChannelState& c, int uid, const UnitState& u) const {
    UnitSummary r;
    r.uid = uid;
    r.count = u.count;
    r.peak_uv = u.count ? static_cast<float>(u.peak_sum / u.count) : 0.0f;
    r.snr = c.noise.sigma > 1e-6f ? std::fabs(r.peak_uv) / c.noise.sigma : 0.0f;
    // 单元要等模型拟合好才有编号，分母从它首次出现算起，否则刚开始时会低一大截。
    const double sec = (sorted_samples_ - u.since) / fs_;
    const int64_t n = uid > 0 ? u.count - 1 : u.count;
    r.rate_hz = sec > 0.1 ? static_cast<float>(n / sec) : 0.0f;
    r.isi_pairs = u.isi_pairs;
    r.isi_short = u.isi_short;
    UnitEvidence e;
    e.bad = c.bad;
    e.count = u.count;
    e.snr = r.snr;
    e.threshold_sigmas = c.noise.sigma > 1e-6f ? std::fabs(c.threshold) / c.noise.sigma : 0.0f;
    e.rate_hz = r.rate_hz;
    e.isi_pairs = u.isi_pairs;
    e.isi_short = u.isi_short;
    r.grade = grade_unit(e, r.isi_ratio);
    return r;
}

std::vector<UnitSummary> StateStore::unit_summaries(int ch) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<UnitSummary> out;
    if (in_range(ch))
        for (const auto& u : ch_[ch].units) out.push_back(summarize(ch_[ch], u.first, u.second));
    return out;
}

std::vector<LabeledWave> StateStore::channel_unit_waveforms(int ch, int uid) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<LabeledWave> out;
    if (!in_range(ch)) return out;
    const auto it = ch_[ch].units.find(uid);
    if (it != ch_[ch].units.end()) out.assign(it->second.waves.begin(), it->second.waves.end());
    return out;
}

std::vector<LabeledWave> StateStore::channel_all_unit_waveforms(int ch, int per_unit) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<LabeledWave> out;
    if (!in_range(ch)) return out;
    for (const auto& u : ch_[ch].units) {
        const auto& w = u.second.waves;
        out.insert(out.end(), w.end() - std::min<size_t>(w.size(), per_unit), w.end());
    }
    return out;
}

std::vector<LabeledWave> StateStore::channel_detail(int ch, int max_waves) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<LabeledWave> out;
    if (!in_range(ch)) return out;
    const auto& d = ch_[ch].detail;
    out.assign(d.end() - std::min<size_t>(d.size(), max_waves), d.end());
    return out;
}

std::vector<float> StateStore::channel_trace(int ch, int max_points) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<float> out;
    if (!in_range(ch)) return out;
    const auto& c = ch_[ch];
    const size_t n = std::min<size_t>(c.filled, std::max(0, max_points));
    out.reserve(n);
    size_t i = (c.head + c.trace.size() - n) % c.trace.size();
    for (size_t k = 0; k < n; ++k) {
        out.push_back(c.trace[i]);
        if (++i == c.trace.size()) i = 0;
    }
    return out;
}

std::vector<RasterEvent> StateStore::raster(double seconds, int64_t& t_end, int64_t& t_from) const {
    std::lock_guard<std::mutex> lk(mtx_);
    t_end = t_end_;
    const int64_t from = t_end_ - static_cast<int64_t>(seconds * fs_);
    t_from = std::max(from, raster_from_);
    // 相邻块之间事件可能有小幅乱序，往前多留一点再逐个过滤。
    std::vector<RasterEvent> out;
    for (auto it = raster_.rbegin(); it != raster_.rend(); ++it) {
        if (it->t < from - static_cast<int64_t>(0.1 * fs_)) break;
        if (it->t >= from) out.push_back(*it);
    }
    return out;
}

GlobalStats StateStore::compute_stats() const {
    std::lock_guard<std::mutex> lk(mtx_);
    GlobalStats s;
    s.total_channels = static_cast<int>(ch_.size());
    s.total_spikes = total_spikes_;
    s.segment = segment_;
    s.seconds = sorted_samples_ / fs_;
    std::vector<float> noise, amp, rms, snr;
    for (const auto& c : ch_) {
        if (c.noise.valid) {
            if (c.bad) ++s.abnormal_channels;
            else {
                ++s.valid_channels;
                s.good_spikes += c.spikes;
                noise.push_back(c.noise.sigma);
                amp.push_back(c.noise.amp99);
                rms.push_back(c.noise.rms);
                snr.push_back(c.noise.amp99 / c.noise.sigma);
            }
        }
        bool any = false;
        for (const auto& u : c.units) {
            if (u.first <= 0) continue;
            any = true;
            ++s.units_total;
            const UnitGrade g = summarize(c, u.first, u.second).grade;
            s.units_good += g == UnitGrade::Good;
            s.units_provisional += g == UnitGrade::Provisional;
        }
        s.sorted_channels += any;
    }
    if (s.valid_channels > 0 && s.seconds > 0)
        s.good_rate_hz = static_cast<float>(s.good_spikes / s.seconds / s.valid_channels);
    s.global_noise = median_of(noise);
    s.global_amplitude = median_of(amp);
    s.global_rms = median_of(rms);
    s.global_snr = median_of(snr);
    return s;
}

}  // namespace app
