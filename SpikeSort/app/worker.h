// 采集工作线程：BlockSource(mock/RHX TCP/内嵌 FIFO) -> C++ 分选器 -> 状态仓。
// 分选循环与数据源解耦，独立程序与 RHX 内嵌模块共用同一份循环。
#ifndef APP_WORKER_H
#define APP_WORKER_H

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "block_source.h"
#include "burst_trigger.h"
#include "spike_log.h"
#include "state_store.h"
#include "sorter/online_sorter.h"

namespace app {

// 保留供界面数据源下拉使用（Worker 本身不再依赖具体来源）。
enum class SourceMode { Mock, Rhx };

// 由连续波形算噪声与幅值统计；会改写 x 的顺序。
ChannelNoise measure_noise(std::vector<float>& x);

class Worker {
public:
    Worker(std::shared_ptr<StateStore> state, std::unique_ptr<BlockSource> source);
    ~Worker();

    bool start();
    void stop();
    // 清除数据：重置分选器内部状态 + 状态仓 + 重启预热 + 清零丢块计数。
    void reset_data();
    // 头台重新扫描后换通道表。layout 是新表的版本号，积压里更早版本的数据块直接丢掉，不会记到新通道名下。
    void change_layout(int layout, std::vector<std::string> names, double sample_rate);
    void accept_layout(int layout) { layout_ = layout; }
    bool running() const { return running_; }
    std::string status() const { return status_; }
    void set_threshold(float uv) { threshold_ = uv; }
    float threshold() const { return threshold_; }
    // 换算法不断开输入：检波尾部交接给新分选器，状态仓开新段，新旧单元不混计。
    void set_sorter(sorter::ClusterMethod method, int max_units);
    void set_auto_threshold(bool on) { auto_threshold_ = on; }
    void set_threshold_multiplier(float m) { threshold_multiplier_ = m; }
    void set_artifact_rejection(bool on);
    void set_recv_buffer_mb(float mb) { source_->set_recv_buffer_bytes(static_cast<int>(mb * 1024 * 1024)); }
    int64_t dropped() const { return source_->dropped(); }
    int queued() const { return source_->queued(); }
    float latency_ms() const { return latency_ms_.load(); }
    int64_t artifacts_suppressed() const;

    // 放电触发：满足条件时回调 (true, 时刻)，条件消失且保持时间过后回调 (false, 时刻)；时刻是 RHX 时间戳，另附它属于第几轮采集。在工作线程调用。
    void set_burst_trigger(bool on, const BurstConfig& cfg, std::function<void(bool, int64_t, int)> cb);
    // 没开自动录时也一直按同样条件试算，只计数、不回调，用来帮人调条件。
    void set_burst_preview(const BurstConfig& cfg);
    int burst_qualified() const { return burst_qualified_; }   // 此刻达标的通道数
    int burst_fires() const { return burst_fires_; }           // 设好条件以来会触发 / 已触发的次数
    std::shared_ptr<SpikeLog> log() const { std::lock_guard<std::mutex> lk(log_mtx_); return log_; }
    // 停止导出：立刻不再收新事件，把这一份交出去（剩余数据写盘可能很慢，由调用方在后台收尾），自己换一份新的。
    std::shared_ptr<SpikeLog> detach_log();

private:
    void loop();
    std::unique_ptr<sorter::OnlineSorter> make_sorter() const;
    std::string method_text() const;
    void refresh_noise(const sorter::WaveformBlock& blk, size_t rows);

    std::shared_ptr<StateStore> state_;
    std::unique_ptr<BlockSource> source_;
    std::unique_ptr<sorter::OnlineSorter> sorter_;
    std::mutex block_mtx_;  // 处理一个数据块期间一直持有；换通道表要等它
    std::atomic<int> layout_{-1};   // 只处理这一版通道表的数据块；−1 不检查
    mutable std::mutex sorter_mtx_;
    sorter::ClusterMethod method_ = sorter::ClusterMethod::Gmm;
    int max_units_ = 4;
    double sample_rate_ = 30000.0;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> reset_requested_{false};
    std::string status_;
    std::atomic<float> threshold_{-50.0f};
    std::atomic<bool> auto_threshold_{false};
    std::atomic<float> threshold_multiplier_{4.5f};
    std::atomic<bool> artifact_reject_{false};
    std::atomic<float> latency_ms_{0.0f};

    // 仅工作线程访问
    std::vector<float> sigma_;      // 按块内行号
    size_t noise_cursor_ = 0;
    std::vector<float> scratch_;

    std::mutex trig_mtx_;
    bool trig_on_ = false;
    bool trig_active_ = false;
    BurstTrigger trig_;
    std::function<void(bool, int64_t, int)> trig_cb_;
    int trig_run_ = -1;
    std::atomic<int> burst_qualified_{0};
    std::atomic<int> burst_fires_{0};
    mutable std::mutex log_mtx_;
    std::shared_ptr<SpikeLog> log_ = std::make_shared<SpikeLog>();
};

}  // namespace app

#endif  // APP_WORKER_H
