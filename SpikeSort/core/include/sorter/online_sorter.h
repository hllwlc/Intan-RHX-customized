// 在线多通道分选器（移植自 Python OnlineGMMSorter）：流式检波 + 每通道滚动模型
// + 异步拟合线程池 + unit 对齐。process_block 逐块；process_blocks 跨块攒批。
#ifndef SORTER_ONLINE_SORTER_H
#define SORTER_ONLINE_SORTER_H

#include <cstdint>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "sorter/detector.h"
#include "sorter/model_fit.h"
#include "sorter/rolling_model.h"
#include "sorter/thread_pool.h"
#include "sorter/types.h"

namespace sorter {

struct SorterConfig {
    ClusterMethod method = ClusterMethod::Gmm;
    int max_units = 4;
    int window = 512;        // 大窗聚类更稳，避免小窗 unit 漂移膨胀
    int min_samples = 64;
    int refit_every = 256;
    float confidence = 0.55f;
    int fit_threads = 4;
    DetectorParams detector;
};

// 单通道滚动模型：波形缓冲 + 拟合参数 + 异步拟合状态。
class ChannelModel {
public:
    explicit ChannelModel(const SorterConfig& cfg) : cfg_(cfg) {}

    // 返回 true 表示该通道刚进入「待拟合」，调用方应把它排进拟合队列。
    bool add(const float* wf, int W);
    bool pending_fit();
    // 取缓冲快照并标记 inflight（调用方持锁）；返回是否应提交拟合。
    bool begin_fit(std::vector<float>& snapshot, int& N, int& W,
                   std::vector<UnitCenter>& prev, int32_t& next_uid);
    void apply_fit(const FitResult& res);
    int32_t predict(const float* wf, std::vector<float>* coords = nullptr);

    std::mutex mtx;
private:
    SorterConfig cfg_;
    std::deque<std::vector<float>> buffer_;
    int since_fit_ = 0;
    bool pending_ = false;
    bool inflight_ = false;
    bool queued_ = false;
    ModelParams params_;
    RollingModel classifier_;
    std::unordered_map<int32_t, std::vector<float>> unit_templates_;  // 累积 uid->模板（跨 refit 稳定对齐）
    int32_t next_uid_ = 1;
    int W_ = 0;
};

class OnlineSorter {
public:
    explicit OnlineSorter(const SorterConfig& cfg = {});
    ~OnlineSorter();

    void reset();
    // 逐块分选，返回带 unit_id 的片段。thresholds 每通道阈值。
    std::vector<SpikeSnippet> process_block(
        const WaveformBlock& block, const std::vector<float>& thresholds);
    // 跨块攒批分选（高负载向量化路径的 C++ 对应）。
    std::vector<SpikeSnippet> process_blocks(
        const std::vector<WaveformBlock>& blocks, const std::vector<float>& thresholds);

    void wait_fit();  // 等待异步拟合完成（对拍/测试用）

    void set_artifact_threshold(float uv) { detector_.set_artifact_threshold(uv); }
    void set_coincident_rejection(bool on) { detector_.set_coincident_rejection(on); }
    int64_t artifacts_suppressed() const { return detector_.artifacts_suppressed(); }
    void adopt_stream(const OnlineSorter& other) { detector_.adopt_stream(other.detector_); }

private:
    std::shared_ptr<ChannelModel> model_for(int ch);
    void request_one_fit();
    void classify_snippets(std::vector<SpikeSnippet>& snips);

    SorterConfig cfg_;
    StreamingDetector detector_;
    std::mutex models_mtx_;
    // 拟合任务各自持有 shared_ptr：清除数据后在跑的任务只写自己那份，不碰已释放内存。
    std::unordered_map<int, std::shared_ptr<ChannelModel>> models_;
    std::deque<int> fit_queue_;  // 待拟合通道，先到先拟合，避免小号通道总插队
    std::atomic<int> active_fits_{0};
    std::mutex wait_mtx_;
    std::condition_variable wait_cv_;
    // 必须最后声明：析构最先执行，等在跑的任务结束后其余成员才释放。
    ThreadPool fit_pool_;
};

}  // namespace sorter

#endif  // SORTER_ONLINE_SORTER_H
