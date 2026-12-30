#include "state_store.h"

#include <chrono>
#include <cmath>

#include "analysis.h"

namespace app {

namespace {
constexpr double kRateWindowS = 2.0;
constexpr double kIsiS = 0.002;       // 2 ms 内算短间隔
constexpr double kDeadS = 0.001;      // 检波器自身 1 ms 内不会再触发
constexpr int64_t kMinUnitSpikes = 50;
constexpr double kSettleS = 0.02;     // 触发窗口走完后再等这么久才统计，等检波器把尾部的峰吐出来
constexpr double kDisorderS = 0.1;    // 相邻块之间事件可能有小幅乱序，查找时留的余量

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
    case UnitGrade::Multi: return "可能混了多个来源";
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
    edges_ = {};
    din_valid_ = false;
    wide_ch_ = -1;
    wide_filled_ = wide_head_ = 0;
    pop_.assign(kPopBins, 0);
    rate_hist_.assign(ch_.size() * kHistCols, 0);
    hist_cover_.assign(kHistCols, 0);
    pop_bin_ = hist_bin_ = 0;
    reset_counts_locked();
}

void StateStore::reset_counts_locked() {
    numbers_stale_ = true;
    for (auto& c : ch_) {
        c.spikes = 0;
        c.recent.clear();
        c.detail.clear();
        c.history.clear();
        c.last_spike = c.last_unit_spike = -1;
        c.units.clear();
    }
    std::fill(pop_.begin(), pop_.end(), 0u);
    std::fill(rate_hist_.begin(), rate_hist_.end(), uint16_t{0});
    std::fill(hist_cover_.begin(), hist_cover_.end(), 0);
    hist_from_ = hist_bin_;
    cover_from_ = -1;
    resp_from_ = 0;
    reset_response_locked();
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
        c.head = c.filled = c.solid = 0;
        c.noise = ChannelNoise{};
        c.has_threshold = false;
        c.bad = false;
    }
    edges_ = {};
    wide_head_ = wide_filled_ = 0;
    ++segment_;
}

void StateStore::record_block(const sorter::WaveformBlock& b) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!have_clock_ || b.timestamp_start != last_raw_end_) {
        const bool forward_gap = have_clock_ && b.timestamp_start > last_raw_end_ &&
                                 b.timestamp_start - last_raw_end_ < static_cast<int64_t>(60 * fs_);
        break_coverage_locked();
        ++span_;
        // 前向小缺口：时钟照常前进；重新开始采集（时间戳归零）：接在上一轮后面。
        if (!forward_gap) {
            offset_ = t_end_ - b.timestamp_start;
            ++run_;
        }
        wide_head_ = wide_filled_ = 0;  // 中间断过就从头攒：补零或硬拼起来做频谱，都会冒出不存在的频率
        for (auto& c : ch_) {
            c.solid = 0;
            for (auto& u : c.units) u.second.last_t = -1;  // 间隔统计不跨缺口
        }
        have_clock_ = true;
    }
    last_raw_end_ = b.timestamp_start + b.block_len;
    t_end_ = last_raw_end_ + offset_;
    last_wall_ms_ = wall_ms();
    advance_bins_locked();
    record_digital_locked(b, t_end_ - b.block_len);
    if (b.wide_channel >= 0 && static_cast<int>(b.wide_uv.size()) == b.block_len) {
        if (b.wide_channel != wide_ch_) {
            wide_ch_ = b.wide_channel;
            wide_head_ = wide_filled_ = 0;
            wide_.assign(kWideSamples, 0.0f);
            wide_end_ = t_end_ - b.block_len;
        }
        if (t_end_ - b.block_len != wide_end_) wide_head_ = wide_filled_ = 0;
        wide_end_ = t_end_;
        for (float v : b.wide_uv) {
            wide_[wide_head_] = v;
            if (++wide_head_ == wide_.size()) wide_head_ = 0;
        }
        wide_filled_ = std::min(wide_.size(), wide_filled_ + b.wide_uv.size());
    }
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
        c.solid = std::min(c.trace.size(), c.solid + b.block_len);
    }
}

void StateStore::record_snippets(const std::vector<sorter::SpikeSnippet>& snips, int block_len) {
    std::lock_guard<std::mutex> lk(mtx_);
    sorted_samples_ += block_len;
    if (cover_from_ < 0) cover_from_ = t_end_ - block_len;
    const double pop_len = kPopBinS * fs_, hist_len = kHistBinS * fs_;
    const auto cover_bin = static_cast<int64_t>(std::max<int64_t>(0, t_end_ - block_len / 2) / hist_len);
    if (cover_bin <= hist_bin_ && cover_bin > hist_bin_ - kHistCols) hist_cover_[cover_bin % kHistCols] += block_len;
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

        c.last_spike = std::max(c.last_spike, t);
        if (s.unit_id > 0) c.last_unit_spike = std::max(c.last_unit_spike, t);
        const auto pb = static_cast<int64_t>(t / pop_len), hb = static_cast<int64_t>(t / hist_len);
        if (!c.bad && pb <= pop_bin_ && pb > pop_bin_ - kPopBins) ++pop_[pb % kPopBins];
        if (hb <= hist_bin_ && hb > hist_bin_ - kHistCols) {
            uint16_t& cell = rate_hist_[static_cast<size_t>(s.channel_index) * kHistCols + hb % kHistCols];
            if (cell < UINT16_MAX) ++cell;
        }

        const float trough = s.waveform_uv.empty() ? 0.0f : *std::min_element(s.waveform_uv.begin(), s.waveform_uv.end());
        c.history.push_back({t, trough, s.unit_id, span_});
        if (static_cast<int>(c.history.size()) > kMaxHistory) c.history.pop_front();

        auto& u = c.units[s.unit_id];
        if (u.count == 0) u.since = s.unit_id > 0 ? sorted_samples_ : 0;
        ++u.count;
        u.peak_sum += trough;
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
        ++raster_seq_;
    }
    const int64_t oldest = t_end_ - static_cast<int64_t>(kRasterSeconds * fs_);
    while (!raster_.empty() && (raster_.front().t < oldest || raster_.size() > kMaxRaster)) {
        raster_from_ = std::max(raster_from_, raster_.front().t);
        raster_.pop_front();
    }
    settle_response_locked();
}

// 把群体发放和发放率历史推进到当前时刻，新的一格先清零。
void StateStore::advance_bins_locked() {
    const auto pop_now = static_cast<int64_t>(t_end_ / (kPopBinS * fs_));
    for (int64_t b = std::max(pop_bin_ + 1, pop_now - kPopBins + 1); b <= pop_now; ++b) pop_[b % kPopBins] = 0;
    pop_bin_ = pop_now;
    const auto hist_now = static_cast<int64_t>(t_end_ / (kHistBinS * fs_));
    for (int64_t b = std::max(hist_bin_ + 1, hist_now - kHistCols + 1); b <= hist_now; ++b) hist_cover_[b % kHistCols] = 0;
    for (int64_t b = std::max(hist_bin_ + 1, hist_now - kHistCols + 1); b <= hist_now; ++b)
        for (size_t ch = 0; ch < ch_.size(); ++ch) rate_hist_[ch * kHistCols + b % kHistCols] = 0;
    hist_bin_ = hist_now;
}

void StateStore::record_digital_locked(const sorter::WaveformBlock& b, int64_t t0) {
    if (static_cast<int>(b.digital_in.size()) != b.block_len) { din_valid_ = false; return; }
    int i = 0;
    if (!din_valid_) {  // 刚开始或断点之后，第一个点只当起始电平，不算边沿
        din_prev_ = b.digital_in[0];
        din_valid_ = true;
        i = 1;
    }
    for (; i < b.block_len; ++i) {
        const uint16_t now = b.digital_in[i];
        const uint16_t diff = now ^ din_prev_;
        if (!diff) continue;
        for (int k = 0; k < 16; ++k) {
            if (!(diff >> k & 1)) continue;
            const bool up = now >> k & 1;
            auto& q = up ? edges_[k].up : edges_[k].down;
            q.push_back(t0 + i);
            if (static_cast<int>(q.size()) > kMaxEdges) q.pop_front();
            edges_[k].up_total += up;
            if (k != resp_.cfg.line || up != resp_.cfg.rising) continue;
            if (resp_backlog_.empty()) add_trigger_locked(t0 + i);
            else resp_backlog_.push_back(t0 + i);  // 旧触发还没回算完，排在后面，最短间隔才判得对
        }
        din_prev_ = now;
    }
}

// 数据出现断点：窗口跨过断点的触发不能用。
void StateStore::break_coverage_locked() {
    // 还没回算完的旧触发，窗口完整的先算完（限时，免得占住工作线程），剩下的如实计入「没算进来」。
    const auto t0 = std::chrono::steady_clock::now();
    while (!resp_backlog_.empty() && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(20)) {
        add_trigger_locked(resp_backlog_.front());
        resp_backlog_.pop_front();
        settle_response_locked();
    }
    resp_.skipped += static_cast<int>(resp_pending_.size());
    const auto gap = static_cast<int64_t>(resp_.cfg.min_gap_ms * fs_ / 1000);
    for (int64_t t : resp_backlog_) {  // 间隔太短的抖动本来就不算触发，也不能算漏掉
        if (resp_last_ >= 0 && t - resp_last_ < gap) continue;
        resp_last_ = t;
        ++resp_.skipped;
    }
    resp_pending_.clear();
    resp_backlog_.clear();
    resp_last_ = -1;  // 上一段的触发不能限制新一段的第一个触发
    cover_from_ = -1;
    din_valid_ = false;
}

void StateStore::reset_response_locked() {
    resp_.trials.clear();
    resp_.skipped = 0;
    resp_pending_.clear();
    resp_backlog_.clear();
    resp_last_ = -1;
    resp_.channels = static_cast<int>(ch_.size());
    resp_.bins = resp_.cfg.line < 0 ? 0 : resp_.cfg.pre_bins() + resp_.cfg.post_bins();
    resp_.counts.assign(static_cast<size_t>(resp_.channels) * resp_.bins, 0u);
}

void StateStore::add_trigger_locked(int64_t t) {
    if (resp_last_ >= 0 && t - resp_last_ < static_cast<int64_t>(resp_.cfg.min_gap_ms * fs_ / 1000)) return;
    resp_last_ = t;
    const auto pre = static_cast<int64_t>(-resp_.cfg.from_ms() * fs_ / 1000);
    if (cover_from_ < 0 || t - pre < std::max(cover_from_, raster_from_)) { ++resp_.skipped; return; }
    resp_pending_.push_back(t);
}

void StateStore::settle_response_locked() {
    const auto wait = static_cast<int64_t>((resp_.cfg.to_ms() / 1000 + kSettleS) * fs_);
    while (!resp_pending_.empty() && resp_pending_.front() + wait <= t_end_) {
        add_trial_locked(resp_pending_.front());
        resp_pending_.pop_front();
    }
}

void StateStore::add_trial_locked(int64_t t) {
    const double bin = resp_.cfg.bin_ms * fs_ / 1000;
    const int pre = resp_.cfg.pre_bins(), post = resp_.cfg.post_bins();
    const auto slack = static_cast<int64_t>(kDisorderS * fs_);
    const auto lo = t - static_cast<int64_t>(pre * bin), hi = t + static_cast<int64_t>(post * bin);
    auto it = std::lower_bound(raster_.begin(), raster_.end(), lo - slack,
                               [](const RasterEvent& e, int64_t v) { return e.t < v; });
    for (; it != raster_.end() && it->t < hi + slack; ++it) {
        const int b = response_bin(it->t - t, bin, pre, post);
        if (b >= 0 && in_range(it->ch)) ++resp_.counts[static_cast<size_t>(it->ch) * resp_.bins + b];
    }
    resp_.trials.push_back(t);
}

void StateStore::set_response(const ResponseConfig& cfg) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (cfg == resp_.cfg) return;
    resp_.cfg = cfg;
    reset_response_locked();
    if (cfg.line < 0 || cfg.line >= 16) return;
    const auto& q = cfg.rising ? edges_[cfg.line].up : edges_[cfg.line].down;
    // 保留时段之外、点「重新累计」之前的旧触发都不算，也不算「没计入」。
    const int64_t from = std::max({cover_from_, raster_from_, resp_from_});
    resp_since_ = t_end_;
    if (cover_from_ >= 0) resp_backlog_.assign(std::lower_bound(q.begin(), q.end(), from), q.end());
}

void StateStore::work_response(double budget_ms) {
    const auto t0 = std::chrono::steady_clock::now();
    auto spent = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
    do {  // 每算完一次触发就放一次锁，工作线程不会被长时间挡住
        std::lock_guard<std::mutex> lk(mtx_);
        if (resp_backlog_.empty()) return;
        const int skipped = resp_.skipped;
        const int64_t t = resp_backlog_.front();
        resp_backlog_.pop_front();
        add_trigger_locked(t);
        if (t < resp_since_) resp_.skipped = skipped;  // 换条件以前的旧触发，窗口伸到保留时段之外的不提示
        settle_response_locked();
    } while (spent() < budget_ms);
}

ResponseConfig StateStore::response_config() const { std::lock_guard<std::mutex> lk(mtx_); return resp_.cfg; }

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
int StateStore::span_index() const { std::lock_guard<std::mutex> lk(mtx_); return span_; }
int64_t StateStore::sorted_samples() const { std::lock_guard<std::mutex> lk(mtx_); return sorted_samples_; }
int64_t StateStore::raw_time() const { std::lock_guard<std::mutex> lk(mtx_); return last_raw_end_; }
int64_t StateStore::clock_offset() const { std::lock_guard<std::mutex> lk(mtx_); return offset_; }
int64_t StateStore::total_spikes() const { std::lock_guard<std::mutex> lk(mtx_); return total_spikes_; }

int64_t StateStore::now_t() const {
    if (!have_clock_) return 0;
    if (frozen_) return t_end_;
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
    r.isi_expected = static_cast<float>(e.isi_pairs * (std::exp(-e.rate_hz * kDeadS) - std::exp(-e.rate_hz * kIsiS)));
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

std::shared_ptr<StateStore> StateStore::freeze() const {
    auto copy = std::make_shared<StateStore>(0);
    std::lock_guard<std::mutex> lk(mtx_);
    static_cast<StoreData&>(*copy) = static_cast<const StoreData&>(*this);
    copy->frozen_ = true;
    return copy;
}

int64_t StateStore::now() const { std::lock_guard<std::mutex> lk(mtx_); return t_end_; }

LiveFrame StateStore::live() const { std::lock_guard<std::mutex> lk(mtx_); return live_locked(); }

std::shared_ptr<const Numbers> StateStore::numbers() const {
    constexpr int64_t kEveryMs = 400;
    std::lock_guard<std::mutex> own(numbers_mtx_);
    const int64_t now = wall_ms();
    if (!numbers_stale_.exchange(false) && numbers_ && now - numbers_ms_ < kEveryMs) return numbers_;
    auto n = std::make_shared<Numbers>();
    n->version = numbers_ ? numbers_->version + 1 : 1;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        n->stats = stats_locked();
        n->live = live_locked();
    }
    numbers_ = n;
    numbers_ms_ = now;
    return n;
}

LiveFrame StateStore::live_locked() const {
    LiveFrame f;
    f.t_end = t_end_;
    f.fs = fs_;
    f.ch.resize(ch_.size());
    const int64_t now = now_t();
    for (size_t i = 0; i < ch_.size(); ++i) {
        const auto& c = ch_[i];
        auto& o = f.ch[i];
        o.rate = rate_locked(c, now);
        for (const auto& u : c.units) o.units += u.first > 0;
        o.bad = c.bad;
        o.measured = c.noise.valid;
        o.last_t = c.last_spike;
        o.last_unit_t = c.last_unit_spike;
        o.sigma = c.noise.sigma;
        o.amp99 = c.noise.amp99;
    }
    return f;
}

std::vector<SpikeMark> StateStore::channel_history(int ch) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_range(ch)) return {};
    return {ch_[ch].history.begin(), ch_[ch].history.end()};
}

ScopeData StateStore::scope(int ch, int max_points) const {
    std::lock_guard<std::mutex> lk(mtx_);
    ScopeData d;
    d.t_end = t_end_;
    d.fs = fs_;
    if (!in_range(ch)) return d;
    const auto& c = ch_[ch];
    const size_t n = std::min<size_t>(c.solid, std::max(0, max_points));
    d.trace.reserve(n);
    size_t i = (c.head + c.trace.size() - n) % c.trace.size();
    for (size_t k = 0; k < n; ++k) {
        d.trace.push_back(c.trace[i]);
        if (++i == c.trace.size()) i = 0;
    }
    const int64_t from = t_end_ - static_cast<int64_t>(n);
    for (auto it = c.history.rbegin(); it != c.history.rend() && it->t >= from; ++it) d.marks.push_back(*it);
    d.threshold = c.threshold;
    d.has_threshold = c.has_threshold;
    return d;
}

std::vector<RasterEvent> StateStore::events_since(uint64_t& cursor, int64_t& t_end) const {
    std::lock_guard<std::mutex> lk(mtx_);
    t_end = t_end_;
    const uint64_t base = raster_seq_ - raster_.size();
    const uint64_t from = std::clamp(cursor, base, raster_seq_);
    cursor = raster_seq_;
    return {raster_.begin() + static_cast<std::ptrdiff_t>(from - base), raster_.end()};
}

std::vector<uint32_t> StateStore::population(int bins, int64_t& end_bin) const {
    std::lock_guard<std::mutex> lk(mtx_);
    bins = std::clamp(bins, 1, kPopBins - 2);
    // 最新一格还没走完，检波又有几毫秒延迟，所以到倒数第二格为止。
    end_bin = pop_bin_ - 2;
    std::vector<uint32_t> out(bins, 0u);
    for (int i = 0; i < bins; ++i) {
        const int64_t b = end_bin - bins + 1 + i;
        if (b >= 0 && b > pop_bin_ - kPopBins) out[i] = pop_[b % kPopBins];
    }
    return out;
}

std::vector<float> StateStore::rate_history(int cols) const {
    std::lock_guard<std::mutex> lk(mtx_);
    cols = std::clamp(cols, 1, kHistCols - 1);
    std::vector<float> out(ch_.size() * cols, -1.0f);
    for (int i = 0; i < cols; ++i) {
        const int64_t b = hist_bin_ - cols + i;
        if (b < hist_from_ || b < 0) continue;
        const double have = hist_cover_[b % kHistCols] / fs_;
        if (have < 0.25 * kHistBinS) continue;  // 这半秒基本没有数据，不能写成 0 Hz
        for (size_t ch = 0; ch < ch_.size(); ++ch)
            out[ch * cols + i] = static_cast<float>(rate_hist_[ch * kHistCols + b % kHistCols] / have);
    }
    return out;
}

std::vector<TriggerLine> StateStore::trigger_lines() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<TriggerLine> out;
    for (int k = 0; k < 16; ++k) {
        const auto& e = edges_[k];
        if (e.up.empty() && e.down.empty()) continue;
        TriggerLine l;
        l.line = k;
        l.rising = e.up_total;
        if (!e.up.empty()) l.last_t = e.up.back();
        const size_t n = std::min<size_t>(e.up.size(), 20);
        if (n >= 2) {
            const double span = static_cast<double>(e.up.back() - e.up[e.up.size() - n]);
            if (span > 0) l.hz = (n - 1) * fs_ / span;
        }
        out.push_back(l);
    }
    return out;
}

std::vector<int64_t> StateStore::trigger_times(int line, bool rising, int64_t from) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (line < 0 || line >= 16) return {};
    const auto& q = rising ? edges_[line].up : edges_[line].down;
    return {std::lower_bound(q.begin(), q.end(), from), q.end()};
}

void StateStore::restart_response() {
    std::lock_guard<std::mutex> lk(mtx_);
    reset_response_locked();
    resp_from_ = t_end_;
}

ResponseResult StateStore::response() const {
    std::lock_guard<std::mutex> lk(mtx_);
    ResponseResult r = resp_;
    r.backlog = static_cast<int>(resp_backlog_.size());
    return r;
}

std::vector<float> StateStore::wide_trace(int& ch, int max_points, int64_t t_end) const {
    std::lock_guard<std::mutex> lk(mtx_);
    ch = wide_ch_;
    const int64_t back = t_end < 0 ? 0 : wide_end_ - t_end;  // 往回退多少点
    std::vector<float> out;
    if (back < 0 || back >= static_cast<int64_t>(wide_filled_)) return out;
    const size_t skip = static_cast<size_t>(back), n = std::min<size_t>(wide_filled_ - skip, std::max(0, max_points));
    out.reserve(n);
    for (size_t k = 0; k < n; ++k) out.push_back(wide_[(wide_head_ + wide_.size() - skip - n + k) % wide_.size()]);
    return out;
}

GlobalStats StateStore::compute_stats() const { std::lock_guard<std::mutex> lk(mtx_); return stats_locked(); }

GlobalStats StateStore::stats_locked() const {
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
            }
        }
        if (c.bad) continue;  // 坏道上的分组不算单元，和小结、单元表一致
        bool any = false;
        for (const auto& u : c.units) {
            if (u.first <= 0) continue;
            any = true;
            ++s.units_total;
            const UnitSummary sum = summarize(c, u.first, u.second);
            const UnitGrade g = sum.grade;
            if (u.second.count >= kMinUnitSpikes) snr.push_back(sum.snr);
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
