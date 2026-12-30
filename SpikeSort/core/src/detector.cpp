#include "sorter/detector.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace sorter {

DetectorParams DetectorParams::for_rate(double fs) {
    DetectorParams p;
    if (fs <= 0.0) return p;
    const double k = fs / 30000.0;
    auto scale = [k](int n, int lo) { return std::max(lo, static_cast<int>(std::lround(n * k))); };
    p.pre_samples = scale(p.pre_samples, 4);
    p.post_samples = scale(p.post_samples, 8);
    p.refractory_samples = scale(p.refractory_samples, 4);
    p.peak_search_window = scale(p.peak_search_window, 2);
    p.coincidence_window = scale(p.coincidence_window, 2);
    p.coincidence_tail = scale(p.coincidence_tail, 8);
    return p;
}

void StreamingDetector::adopt_stream(const StreamingDetector& o) {
    if (o.tail_len_ != tail_len_ || o.p_.pre_samples != p_.pre_samples) return;
    tail_ = o.tail_;
    tail_channels_ = o.tail_channels_;
    tail_len_actual_ = o.tail_len_actual_;
    tail_ts_start_ = o.tail_ts_start_;
    tail_end_ts_ = o.tail_end_ts_;
    next_cross_ts_ = o.next_cross_ts_;
    channel_indices_ = o.channel_indices_;
    next_allowed_ts_ = o.next_allowed_ts_;
    recent_ = o.recent_;
    held_ = o.held_;
    quiet_from_ = o.quiet_from_;
    quiet_until_ = o.quiet_until_;
    artifacts_suppressed_.store(o.artifacts_suppressed_.load());
}

// 开了剔除时：按时间排好后滑窗数「不同通道」，达到门槛的窗内事件整体剔除；
// 之后 coincidence_tail 内的零星事件是放大器恢复时的余波，也剔除。
// horizon：早于它的峰已经到齐。更晚的峰（剔除时再加一个窗长）先扣住，和下一块一起定，
// 这样分块处理和整段处理结果一致，跨块输出也不会时间倒退。
void StreamingDetector::filter_coincident(std::vector<SpikeSnippet>& snips, int num_channels, int64_t horizon) {
    snips.insert(snips.end(), std::make_move_iterator(held_.begin()), std::make_move_iterator(held_.end()));
    held_.clear();
    std::stable_sort(snips.begin(), snips.end(), [](const SpikeSnippet& a, const SpikeSnippet& b) { return a.timestamp < b.timestamp; });
    const bool on = p_.reject_coincident && num_channels >= p_.coincidence_min_channels;
    const int64_t win = on ? p_.coincidence_window : 0;
    std::vector<char> rejected(snips.size(), 0);
    if (on) {
        const int min_hits = std::max(6, static_cast<int>(std::ceil(p_.coincidence_ratio * num_channels)));
        struct Entry { int64_t ts; int32_t ch; int idx; };
        std::vector<Entry> es;
        es.reserve(recent_.size() + snips.size());
        for (const auto& r : recent_) es.push_back({r.first, r.second, -1});
        for (size_t i = 0; i < snips.size(); ++i)
            es.push_back({snips[i].timestamp, snips[i].channel_index, static_cast<int>(i)});
        std::sort(es.begin(), es.end(), [](const Entry& a, const Entry& b) { return a.ts < b.ts; });

        std::unordered_map<int32_t, int> count;
        int distinct = 0;
        size_t left = 0, marked = 0;
        for (size_t right = 0; right < es.size(); ++right) {
            const int64_t ts = es[right].ts;
            if (count[es[right].ch]++ == 0) ++distinct;
            while (ts - es[left].ts > win) {
                if (--count[es[left].ch] == 0) --distinct;
                ++left;
            }
            if (distinct >= min_hits) {
                for (size_t k = std::max(left, marked); k <= right; ++k) {
                    if (es[k].idx >= 0) rejected[es[k].idx] = 1;
                    marked = k + 1;
                }
                if (ts > quiet_until_ || ts < quiet_from_) quiet_from_ = ts;  // 新的一次伪迹；连着的只延长
                quiet_until_ = std::max(quiet_until_, ts + p_.coincidence_tail);
            } else if (ts >= quiet_from_ && ts <= quiet_until_ && es[right].idx >= 0) {
                rejected[es[right].idx] = 1;
            }
        }
        recent_.clear();  // 被扣住的峰下一块会重新参与，不放进来，免得数两次
        for (const auto& e : es) {
            const bool pending = e.idx >= 0 && !rejected[e.idx] && e.ts + win >= horizon;
            if (e.ts + 2 * win >= horizon && !pending) recent_.emplace_back(e.ts, e.ch);
        }
    } else {
        recent_.clear();
        quiet_from_ = INT64_MAX;
        quiet_until_ = INT64_MIN;
    }
    size_t w = 0;
    for (size_t i = 0; i < snips.size(); ++i) {
        if (rejected[i]) { artifacts_suppressed_++; continue; }
        if (snips[i].timestamp + win >= horizon) { held_.push_back(std::move(snips[i])); continue; }
        if (w != i) snips[w] = std::move(snips[i]);
        ++w;
    }
    snips.resize(w);
}

StreamingDetector::StreamingDetector(const DetectorParams& params) : p_(params) {
    search_window_ = std::max(1, std::min(p_.peak_search_window, p_.post_samples));
    tail_len_ = p_.pre_samples + p_.post_samples + search_window_ + 1;
}

void StreamingDetector::reset() {
    tail_.clear();
    tail_channels_ = 0;
    tail_len_actual_ = 0;
    tail_ts_start_ = 0;
    tail_end_ts_ = 0;
    next_cross_ts_ = 0;
    channel_indices_.clear();
    next_allowed_ts_.clear();
    recent_.clear();
    held_.clear();
    quiet_from_ = INT64_MAX;
    quiet_until_ = INT64_MIN;
    artifacts_suppressed_.store(0);
}

std::vector<SpikeSnippet> StreamingDetector::process_block(
    const WaveformBlock& block, const std::vector<float>& thresholds_uv) {
    const int C = block.num_channels;
    const int T = block.block_len;
    std::vector<SpikeSnippet> snippets;
    if (C == 0 || T == 0) return snippets;

    const bool contiguous =
        !tail_.empty() && !channel_indices_.empty() &&
        block.timestamp_start == tail_end_ts_ &&
        block.channel_indices == channel_indices_;

    // 拼接 combined = tail + block（沿时间轴）。
    int64_t combined_ts_start;
    int min_cross_idx;
    int comb_len;
    std::vector<float> combined;
    if (contiguous) {
        comb_len = tail_len_actual_ + T;
        combined_ts_start = tail_ts_start_;
        min_cross_idx = std::max(
            p_.pre_samples, static_cast<int>(next_cross_ts_ - combined_ts_start));
        combined.resize(static_cast<size_t>(C) * comb_len);
        for (int ch = 0; ch < C; ++ch) {
            float* dst = combined.data() + static_cast<size_t>(ch) * comb_len;
            const float* trow = tail_.data() + static_cast<size_t>(ch) * tail_len_actual_;
            std::copy(trow, trow + tail_len_actual_, dst);
            std::copy(block.row(ch), block.row(ch) + T, dst + tail_len_actual_);
        }
    } else {
        next_allowed_ts_.clear();
        recent_.clear();
        held_.clear();  // 断点之前没定论的峰和检波尾部一样丢弃
        quiet_from_ = INT64_MAX;
        quiet_until_ = INT64_MIN;  // 时间戳可能从头计，旧的截止时刻作废
        comb_len = T;
        combined_ts_start = block.timestamp_start;
        min_cross_idx = p_.pre_samples;
        combined = block.samples_uv;
    }

    const int safe_cross_end =
        std::max(min_cross_idx, comb_len - p_.post_samples - search_window_);

    if (safe_cross_end > min_cross_idx && comb_len >= p_.pre_samples + p_.post_samples) {
        // 逐通道、idx 升序扫描过阈点（与 np.nonzero 行优先顺序一致）。
        for (int ch = 0; ch < C; ++ch) {
            const float* trace = combined.data() + static_cast<size_t>(ch) * comb_len;
            const float thr = thresholds_uv[ch];
            const int32_t ch_idx = block.channel_indices[ch];
            for (int idx = min_cross_idx; idx < safe_cross_end; ++idx) {
                if (!(trace[idx] <= thr && trace[idx - 1] > thr)) continue;
                const int64_t cross_ts = combined_ts_start + idx;
                auto it = next_allowed_ts_.find(ch_idx);
                const int64_t allowed = (it != next_allowed_ts_.end()) ? it->second : combined_ts_start;
                if (cross_ts < allowed) continue;

                const int local_end = std::min(comb_len - p_.post_samples, idx + search_window_);
                int peak_idx = idx;
                float min_val = trace[idx];
                for (int k = idx + 1; k < local_end; ++k) {
                    if (trace[k] < min_val) { min_val = trace[k]; peak_idx = k; }
                }
                const int64_t peak_ts = combined_ts_start + peak_idx;
                next_allowed_ts_[ch_idx] = peak_ts + p_.refractory_samples;

                const int start = peak_idx - p_.pre_samples;
                const int end = peak_idx + p_.post_samples;
                if (start < 0 || end > comb_len) continue;
                SpikeSnippet snip;
                snip.timestamp = peak_ts;
                snip.channel_index = ch_idx;
                snip.waveform_uv.assign(trace + start, trace + end);
                snip.unit_id = 0;
                if (p_.max_abs_artifact_uv >= 0.0f) {
                    float mx = 0.0f;
                    for (float v : snip.waveform_uv) mx = std::max(mx, std::fabs(v));
                    if (mx > p_.max_abs_artifact_uv) { artifacts_suppressed_++; continue; }
                }
                snippets.push_back(std::move(snip));
            }
        }
    }

    // 更新尾部缓存。
    const int keep_len = std::min(comb_len, tail_len_);
    tail_channels_ = C;
    tail_len_actual_ = keep_len;
    tail_.resize(static_cast<size_t>(C) * keep_len);
    for (int ch = 0; ch < C; ++ch) {
        const float* src = combined.data() + static_cast<size_t>(ch) * comb_len + (comb_len - keep_len);
        float* dst = tail_.data() + static_cast<size_t>(ch) * keep_len;
        std::copy(src, src + keep_len, dst);
    }
    tail_ts_start_ = combined_ts_start + (comb_len - keep_len);
    tail_end_ts_ = combined_ts_start + comb_len;
    next_cross_ts_ = combined_ts_start + safe_cross_end;
    channel_indices_ = block.channel_indices;

    filter_coincident(snippets, C, next_cross_ts_);
    return snippets;
}

}  // namespace sorter
