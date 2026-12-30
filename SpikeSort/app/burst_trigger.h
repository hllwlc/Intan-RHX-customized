// 放电触发判据：滑窗内有足够多的通道各自放电足够多次，即认为「有放电」。
// 只看好道；满足后保持 hold 秒，避免录制被短暂停顿切碎。
#ifndef APP_BURST_TRIGGER_H
#define APP_BURST_TRIGGER_H

#include <algorithm>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <utility>
#include <vector>

namespace app {

struct BurstConfig {
    int min_channels = 3;
    int min_spikes = 3;      // 每个通道
    double window_s = 0.5;
    double hold_s = 1.0;
};

class BurstTrigger {
public:
    void configure(const BurstConfig& c) { cfg_ = c; reset(); }
    void reset() { events_.clear(); count_.clear(); qualified_ = 0; active_until_ = INT64_MIN; }

    // events: (时刻, 通道)，时刻用样本时钟；now 为本块末尾。返回当前是否处于触发状态。
    bool update(std::vector<std::pair<int64_t, int>> events, int64_t now, double fs) {
        if (now < last_now_) reset();  // 采集重新开始，时间戳归零
        last_now_ = now;
        std::sort(events.begin(), events.end());
        for (const auto& e : events) {
            events_.push_back(e);
            if (++count_[e.second] == cfg_.min_spikes) ++qualified_;
        }
        const int64_t from = now - static_cast<int64_t>(cfg_.window_s * fs);
        while (!events_.empty() && events_.front().first < from) {
            if (count_[events_.front().second]-- == cfg_.min_spikes) --qualified_;
            events_.pop_front();
        }
        if (qualified_ >= cfg_.min_channels)
            active_until_ = now + static_cast<int64_t>(cfg_.hold_s * fs);
        return now <= active_until_;
    }

    // 眼下窗口里已达标的通道数，界面用来显示「还差几道」。
    int qualified() const { return qualified_; }
    const BurstConfig& config() const { return cfg_; }

private:
    BurstConfig cfg_;
    std::deque<std::pair<int64_t, int>> events_;
    std::unordered_map<int, int> count_;
    int qualified_ = 0;
    int64_t active_until_ = INT64_MIN;
    int64_t last_now_ = INT64_MIN;
};

}  // namespace app

#endif  // APP_BURST_TRIGGER_H
