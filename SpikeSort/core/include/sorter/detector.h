// 跨块连续 Spike 检波器（移植自 Python online_sorter._StreamingBlockDetector）。
// 通过尾部重叠缓存消除块边界漏检与重复触发；负向过阈 + 波谷对齐截取片段。
#ifndef SORTER_DETECTOR_H
#define SORTER_DETECTOR_H

#include <cstdint>
#include <atomic>
#include <unordered_map>
#include <utility>
#include <vector>

#include "sorter/types.h"

namespace sorter {

struct DetectorParams {
    int pre_samples = 20;
    int post_samples = 40;
    int refractory_samples = 30;
    int peak_search_window = 12;
    float max_abs_artifact_uv = -1.0f;  // <0 表示不启用伪迹幅值剔除
    // 同步伪迹：短窗内跨多通道同时过阈（电刺激/共模干扰），规则与 Python 版一致。
    bool reject_coincident = false;
    float coincidence_ratio = 0.5f;
    int coincidence_min_channels = 8;
    int coincidence_window = 18;
    int coincidence_tail = 90;             // 同步伪迹之后这么久内的事件一并剔除（3 ms，放大器还在恢复）

    // 各窗长按 30 kHz 下的时长定义，其他采样率按比例换算。
    static DetectorParams for_rate(double fs);
};

class StreamingDetector {
public:
    explicit StreamingDetector(const DetectorParams& params = {});

    void reset();

    // 处理单个连续块，返回检出片段（unit_id=0）。thresholds 为每通道阈值（µV）。
    std::vector<SpikeSnippet> process_block(
        const WaveformBlock& block, const std::vector<float>& thresholds_uv);

    void set_artifact_threshold(float uv) { p_.max_abs_artifact_uv = uv; }
    void set_coincident_rejection(bool on) { p_.reject_coincident = on; recent_.clear(); }
    // 接过另一个检波器的跨块尾部，换算法时不漏掉边界上的峰。
    void adopt_stream(const StreamingDetector& other);
    const DetectorParams& params() const { return p_; }
    int64_t artifacts_suppressed() const { return artifacts_suppressed_.load(); }

private:
    // horizon：以后再检出的峰都不早于这一刻。离它不到一个窗的峰先扣住，等下一块到了再判，
    // 否则伪迹正好跨在两次提交之间时，前一半会漏剔。
    void filter_coincident(std::vector<SpikeSnippet>& snips, int num_channels, int64_t horizon);

    DetectorParams p_;
    std::atomic<int64_t> artifacts_suppressed_{0};
    int search_window_;
    int tail_len_;
    std::vector<float> tail_;             // (C*tail_len,) 行优先
    int tail_channels_ = 0;
    int tail_len_actual_ = 0;
    int64_t tail_ts_start_ = 0;
    int64_t tail_end_ts_ = 0;
    int64_t next_cross_ts_ = 0;
    std::vector<int32_t> channel_indices_;
    std::unordered_map<int32_t, int64_t> next_allowed_ts_;
    std::vector<std::pair<int64_t, int32_t>> recent_;  // 最近已有定论的事件（跨块判同步）
    std::vector<SpikeSnippet> held_;                   // 还不能定论、扣到下一块的峰
    int64_t quiet_from_ = INT64_MAX, quiet_until_ = INT64_MIN;  // 最近一次同步伪迹的余波区间，只剔落在里面的峰
};

}  // namespace sorter

#endif  // SORTER_DETECTOR_H
