#include "worker.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace app {

namespace {
constexpr float kMinThresholdUv = 5.0f;
constexpr double kWarmupS = 0.4;        // 预热：只攒噪声估阈值，不检波
constexpr double kNoiseRefreshS = 1.0;  // 每个通道约 1 秒重估一次噪声，分摊到各块

float select_median(std::vector<float>& v) {
    const size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + mid, v.end());
    const float hi = v[mid];
    if (v.size() % 2) return hi;
    return 0.5f * (hi + *std::max_element(v.begin(), v.begin() + mid));
}
}  // namespace

ChannelNoise measure_noise(std::vector<float>& x) {
    ChannelNoise r;
    if (x.size() < 64) return r;
    double sum = 0.0, sq = 0.0;
    for (float v : x) { sum += v; sq += static_cast<double>(v) * v; }
    const double n = static_cast<double>(x.size());
    r.rms = static_cast<float>(std::sqrt(sq / n));
    r.stdev = static_cast<float>(std::sqrt(std::max(0.0, sq / n - (sum / n) * (sum / n))));
    const float med = select_median(x);
    // dev 用来算 MAD；x 原位换成 |x| 用来取 99 分位。
    std::vector<float> dev(x.size());
    for (size_t i = 0; i < x.size(); ++i) { dev[i] = std::fabs(x[i] - med); x[i] = std::fabs(x[i]); }
    r.mad = select_median(dev);
    r.sigma = 1.4826f * r.mad;
    const double rank = 0.99 * (n - 1);
    const size_t lo = static_cast<size_t>(rank);
    std::nth_element(x.begin(), x.begin() + lo, x.end());
    const float a = x[lo];
    const float b = lo + 1 < x.size() ? *std::min_element(x.begin() + lo + 1, x.end()) : a;
    r.amp99 = static_cast<float>(a + (rank - lo) * (b - a));
    r.valid = true;
    return r;
}

Worker::Worker(std::shared_ptr<StateStore> state, std::unique_ptr<BlockSource> source)
    : state_(std::move(state)), source_(std::move(source)) {
    if (source_->sample_rate() > 0) sample_rate_ = source_->sample_rate();
    sorter_ = make_sorter();
}

Worker::~Worker() { stop(); }

std::unique_ptr<sorter::OnlineSorter> Worker::make_sorter() const {
    sorter::SorterConfig cfg;
    cfg.method = method_;
    cfg.max_units = max_units_;
    cfg.detector = sorter::DetectorParams::for_rate(sample_rate_);
    auto s = std::make_unique<sorter::OnlineSorter>(cfg);
    s->set_coincident_rejection(artifact_reject_);
    return s;
}

std::string Worker::method_text() const {
    const std::string cap = "（最多 " + std::to_string(max_units_) + " 组）";
    switch (method_) {
    case sorter::ClusterMethod::Kmeans: return "PCA + K-means" + cap;
    case sorter::ClusterMethod::Bayes: return "PCA + Bayesian EM" + cap;
    default: return "PCA + GMM" + cap;
    }
}

void Worker::set_sorter(sorter::ClusterMethod method, int max_units) {
    std::unique_ptr<sorter::OnlineSorter> old;
    {
        std::lock_guard<std::mutex> lk(sorter_mtx_);
        if (method == method_ && max_units == max_units_) return;
        method_ = method;
        max_units_ = max_units;
        auto fresh = make_sorter();
        fresh->adopt_stream(*sorter_);
        old = std::move(sorter_);
        sorter_ = std::move(fresh);
        state_->begin_segment();
        log()->label_segment(state_->segment(), method_text());
    }
    // old 在锁外释放：等在跑的拟合收尾时不耽误数据处理。
}

void Worker::set_artifact_rejection(bool on) {
    artifact_reject_ = on;
    std::lock_guard<std::mutex> lk(sorter_mtx_);
    if (sorter_) sorter_->set_coincident_rejection(on);
}

int64_t Worker::artifacts_suppressed() const {
    std::lock_guard<std::mutex> lk(sorter_mtx_);
    return sorter_ ? sorter_->artifacts_suppressed() : 0;
}

void Worker::set_burst_trigger(bool on, const BurstConfig& cfg, std::function<void(bool, int64_t, int)> cb) {
    std::lock_guard<std::mutex> lk(trig_mtx_);
    trig_on_ = on;
    trig_active_ = false;
    trig_.configure(cfg);
    trig_cb_ = std::move(cb);
    burst_qualified_ = 0;
    burst_fires_ = 0;
}

void Worker::set_burst_preview(const BurstConfig& cfg) {
    std::lock_guard<std::mutex> lk(trig_mtx_);
    if (trig_on_) return;  // 正在等放电时条件不许变
    trig_active_ = false;
    trig_.configure(cfg);
    burst_qualified_ = 0;
    burst_fires_ = 0;
}

bool Worker::start() {
    if (running_) return true;
    stop_ = false;
    std::string err;
    if (source_->start(err)) {
        status_ = "已连接：" + std::to_string(source_->num_channels()) + " 通道";
        running_ = true;
        log()->label_segment(state_->segment(), method_text());
        thread_ = std::thread([this] { loop(); });
        return true;
    }
    status_ = "连接失败：" + err;
    running_ = false;
    return false;
}

void Worker::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (source_) source_->stop();
    log()->stop();
    running_ = false;
}

std::shared_ptr<SpikeLog> Worker::detach_log() {
    std::lock_guard<std::mutex> lk(log_mtx_);
    auto old = log_;
    old->close_intake();
    log_ = std::make_shared<SpikeLog>();
    log_->copy_labels(*old);
    return old;
}

void Worker::reset_data() {
    {
        std::lock_guard<std::mutex> lk(sorter_mtx_);
        if (sorter_) sorter_->reset();  // 清模型/模板/unit 编号/检波器尾缓冲
        state_->clear();
        log()->label_segment(state_->segment(), method_text());
        reset_requested_.store(true);   // 循环下一轮重置预热与阈值
    }
    if (source_) source_->reset_dropped();
}

void Worker::change_layout(int layout, std::vector<std::string> names, double sample_rate) {
    std::lock_guard<std::mutex> block(block_mtx_);
    layout_ = layout;
    state_->set_channels(std::move(names), sample_rate);
    if (sample_rate > 0 && sample_rate != sample_rate_) {
        std::lock_guard<std::mutex> lk(sorter_mtx_);
        sample_rate_ = sample_rate;
        sorter_ = make_sorter();
    }
    reset_data();  // 放在后面：重置后的段号要重新登记所用算法
}

void Worker::refresh_noise(const sorter::WaveformBlock& blk, size_t rows) {
    const size_t C = static_cast<size_t>(blk.num_channels);
    for (size_t k = 0; k < std::min(rows, C); ++k) {
        const size_t r = noise_cursor_;
        noise_cursor_ = (noise_cursor_ + 1) % C;
        const int ch = blk.channel_indices[r];
        scratch_ = state_->channel_trace(ch, StateStore::kNoiseWindow);
        const ChannelNoise n = measure_noise(scratch_);
        if (n.valid) {
            sigma_[r] = n.sigma;
            state_->set_channel_noise(ch, n);
        }
        if (noise_cursor_ == 0) state_->update_bad_channels();
    }
}

void Worker::loop() {
    int64_t samples_seen = 0;
    bool warm = false;
    std::vector<int32_t> layout;
    std::vector<float> thr, shown;
    std::vector<SpikeRow> rows;
    while (!stop_) {
        auto blocks = source_->poll_waveform_blocks(32);
        if (blocks.empty()) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
        for (const auto& blk : blocks) {
            if (stop_) break;
            // 新一版通道表的块比界面先到：等界面换好表再处理，不能记进旧表
            while (!stop_ && layout_ >= 0 && blk.layout > layout_) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            std::lock_guard<std::mutex> busy(block_mtx_);
            if (blk.num_channels == 0 || (layout_ >= 0 && blk.layout != layout_)) continue;
            const size_t C = static_cast<size_t>(blk.num_channels);
            if (reset_requested_.exchange(false) || blk.channel_indices != layout) {
                layout = blk.channel_indices;
                samples_seen = 0;
                warm = false;
                noise_cursor_ = 0;
                sigma_.assign(C, 0.0f);
                thr.assign(C, 0.0f);
                shown.assign(C, 1.0f);
            }
            state_->record_block(blk);
            samples_seen += blk.block_len;
            if (samples_seen <= static_cast<int64_t>(kWarmupS * sample_rate_)) continue;
            if (!warm) {
                refresh_noise(blk, C);
                warm = true;
            } else {
                refresh_noise(blk, static_cast<size_t>(std::ceil(
                    C * blk.block_len / (kNoiseRefreshS * sample_rate_))));
            }
            // 阈值每块重算（只是乘法），改倍数或切固定值立即生效；第 r 行对应 channel_indices[r]。
            const bool automatic = auto_threshold_;
            for (size_t r = 0; r < C; ++r) {
                thr[r] = automatic ? std::min(-kMinThresholdUv, -threshold_multiplier_.load() * sigma_[r])
                                   : threshold_.load();
                if (thr[r] != shown[r]) {
                    state_->set_channel_threshold(blk.channel_indices[r], thr[r]);
                    shown[r] = thr[r];
                }
            }

            std::vector<sorter::SpikeSnippet> snips;
            rows.clear();
            const auto log = this->log();
            const int log_session = log->session();
            int segment = 0;
            int64_t exposure = 0;
            {
                std::lock_guard<std::mutex> lk(sorter_mtx_);
                if (reset_requested_) continue;  // 清除刚发生，本块按新会话重来
                const auto t0 = std::chrono::steady_clock::now();
                snips = sorter_->process_block(blk, thr);
                const float ms = std::chrono::duration<float, std::milli>(
                    std::chrono::steady_clock::now() - t0).count();
                latency_ms_ = 0.9f * latency_ms_.load() + 0.1f * ms;
                state_->record_snippets(snips, blk.block_len);
                if (log_session) {
                    const int run = state_->run_index(), span = state_->span_index();
                    segment = state_->segment();
                    exposure = state_->sorted_samples();
                    for (const auto& s : snips) {
                        SpikeRow r;
                        r.timestamp = s.timestamp;
                        r.channel = s.channel_index;
                        r.unit = s.unit_id;
                        r.peak_uv = *std::min_element(s.waveform_uv.begin(), s.waveform_uv.end());
                        r.segment = segment;
                        r.run = run;
                        r.span = span;
                        r.exposure = exposure;
                        r.sigma_uv = state_->channel_noise(s.channel_index).sigma;
                        r.threshold_uv = state_->channel_threshold(s.channel_index, 0.0f);
                        r.bad = state_->channel_bad(s.channel_index);
                        rows.push_back(r);
                    }
                }
            }
            log->push(log_session, rows, segment, exposure, blk.block_len);

            std::lock_guard<std::mutex> lk(trig_mtx_);
            {
                std::vector<std::pair<int64_t, int>> ev;
                for (const auto& s : snips)
                    if (!state_->channel_bad(s.channel_index)) ev.emplace_back(s.timestamp, s.channel_index);
                const int64_t now = blk.timestamp_start + blk.block_len;
                if (std::exchange(trig_run_, blk.run) != blk.run) {  // 新一轮采集，上一轮没完的放电不算数
                    trig_.reset();
                    trig_active_ = false;
                }
                const bool on = trig_.update(std::move(ev), now, sample_rate_);
                burst_qualified_ = trig_.qualified();
                if (on != trig_active_) {
                    trig_active_ = on;
                    if (on) ++burst_fires_;
                    if (trig_on_ && trig_cb_) trig_cb_(on, now, blk.run);
                }
            }
        }
    }
}

}  // namespace app
