#include "sorter/online_sorter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>

namespace sorter {

// ---- ChannelModel ----
bool ChannelModel::add(const float* wf, int W) {
    std::lock_guard<std::mutex> lk(mtx);
    W_ = W;
    buffer_.emplace_back(wf, wf + W);
    if (static_cast<int>(buffer_.size()) > cfg_.window) buffer_.pop_front();
    since_fit_++;
    if (static_cast<int>(buffer_.size()) >= cfg_.min_samples &&
        (!params_.ready || since_fit_ >= cfg_.refit_every))
        pending_ = true;
    if (!pending_ || inflight_ || queued_) return false;
    queued_ = true;
    return true;
}

bool ChannelModel::pending_fit() {
    std::lock_guard<std::mutex> lk(mtx);
    return pending_ && !inflight_;
}

bool ChannelModel::begin_fit(std::vector<float>& snapshot, int& N, int& W,
                             std::vector<UnitCenter>& prev, int32_t& next_uid) {
    std::lock_guard<std::mutex> lk(mtx);
    queued_ = false;
    if (!pending_ || inflight_) return false;
    pending_ = false;
    inflight_ = true;
    since_fit_ = 0;
    N = static_cast<int>(buffer_.size());
    W = W_;
    snapshot.clear();
    snapshot.reserve(static_cast<size_t>(N) * W);
    for (const auto& w : buffer_) snapshot.insert(snapshot.end(), w.begin(), w.end());
    prev.clear();
    for (const auto& kv : unit_templates_) prev.emplace_back(kv.first, kv.second);
    next_uid = next_uid_;
    return true;
}

void ChannelModel::apply_fit(const FitResult& res) {
    std::lock_guard<std::mutex> lk(mtx);
    if (res.ok) {
        params_ = res.params;
        classifier_.set_params(res.params);
        for (const auto& uc : res.unit_centers) unit_templates_[uc.first] = uc.second;
        next_uid_ = res.next_uid;
    }
    inflight_ = false;
}

int32_t ChannelModel::predict(const float* wf, std::vector<float>* coords) {
    std::lock_guard<std::mutex> lk(mtx);
    return classifier_.predict(wf, coords);
}

// ---- OnlineSorter ----
OnlineSorter::OnlineSorter(const SorterConfig& cfg)
    : cfg_(cfg), detector_(cfg.detector), fit_pool_(cfg.fit_threads) {}

OnlineSorter::~OnlineSorter() = default;

void OnlineSorter::reset() {
    // 没开跑的旧拟合直接丢弃；在跑的任务自己持有模型，跑完写进已脱离的旧模型。
    const int dropped = fit_pool_.clear_pending();
    if (dropped > 0) {
        { std::lock_guard<std::mutex> lk(wait_mtx_); active_fits_ -= dropped; }
        wait_cv_.notify_all();
    }
    {
        std::lock_guard<std::mutex> lk(models_mtx_);
        models_.clear();
        fit_queue_.clear();
    }
    detector_.reset();
}

std::shared_ptr<ChannelModel> OnlineSorter::model_for(int ch) {
    std::lock_guard<std::mutex> lk(models_mtx_);
    auto& m = models_[ch];
    if (!m) m = std::make_shared<ChannelModel>(cfg_);
    return m;
}

// 从队首取待拟合通道提交；在途任务有上限，不会越积越多。
void OnlineSorter::request_one_fit() {
    const int max_active = 2 * std::max(1, cfg_.fit_threads);
    while (active_fits_ < max_active) {
        std::shared_ptr<ChannelModel> m;
        {
            std::lock_guard<std::mutex> lk(models_mtx_);
            if (fit_queue_.empty()) return;
            auto it = models_.find(fit_queue_.front());
            fit_queue_.pop_front();
            if (it != models_.end()) m = it->second;
        }
        if (!m) continue;
        std::vector<float> snapshot; int N = 0, W = 0;
        std::vector<UnitCenter> prev; int32_t next_uid = 1;
        if (!m->begin_fit(snapshot, N, W, prev, next_uid)) continue;
        SorterConfig cfg = cfg_;
        active_fits_++;
        fit_pool_.submit([this, m, snapshot = std::move(snapshot), N, W, prev = std::move(prev),
                          next_uid, cfg]() {
            FitResult res = fit_model(snapshot, N, W, cfg.method, cfg.max_units,
                                      prev, next_uid, cfg.confidence);
            m->apply_fit(res);
            {
                std::lock_guard<std::mutex> lk(wait_mtx_);
                active_fits_--;
            }
            wait_cv_.notify_all();
        });
    }
}

void OnlineSorter::classify_snippets(std::vector<SpikeSnippet>& snips) {
    for (auto& snip : snips) {
        auto m = model_for(snip.channel_index);
        snip.unit_id = m->predict(snip.waveform_uv.data(), &snip.feature_coords);
        if (m->add(snip.waveform_uv.data(), static_cast<int>(snip.waveform_uv.size()))) {
            std::lock_guard<std::mutex> lk(models_mtx_);
            fit_queue_.push_back(snip.channel_index);
        }
    }
}

std::vector<SpikeSnippet> OnlineSorter::process_block(
    const WaveformBlock& block, const std::vector<float>& thresholds) {
    auto snips = detector_.process_block(block, thresholds);
    classify_snippets(snips);
    request_one_fit();
    std::sort(snips.begin(), snips.end(), [](const SpikeSnippet& a, const SpikeSnippet& b) {
        if (a.timestamp != b.timestamp) return a.timestamp < b.timestamp;
        return a.channel_index < b.channel_index;
    });
    return snips;
}

std::vector<SpikeSnippet> OnlineSorter::process_blocks(
    const std::vector<WaveformBlock>& blocks, const std::vector<float>& thresholds) {
    std::vector<SpikeSnippet> all;
    for (const auto& block : blocks) {
        auto snips = detector_.process_block(block, thresholds);
        classify_snippets(snips);
        for (auto& s : snips) all.push_back(std::move(s));
    }
    request_one_fit();
    std::sort(all.begin(), all.end(), [](const SpikeSnippet& a, const SpikeSnippet& b) {
        if (a.timestamp != b.timestamp) return a.timestamp < b.timestamp;
        return a.channel_index < b.channel_index;
    });
    return all;
}

void OnlineSorter::wait_fit() {
    std::unique_lock<std::mutex> lk(wait_mtx_);
    wait_cv_.wait_for(lk, std::chrono::seconds(5),
                      [this] { return active_fits_ == 0 && fit_pool_.pending() == 0; });
}

}  // namespace sorter
