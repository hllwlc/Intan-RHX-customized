// 分选事件落盘：后台线程写 CSV，不占分选线程。写不过来时丢弃并计数，不阻塞采集。
// 停止时另写一份单元汇总表，只统计真正写进 CSV 的事件，换算法前后的每一段都保留。
#ifndef APP_SPIKE_LOG_H
#define APP_SPIKE_LOG_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace app {

struct SpikeRow {
    // RHX 原始时间戳（样本数）。手动录的 .rhd 用同一时间戳；触发录制的 .rhd 以触发时刻为 0，
    // 要减去「_录音对照.csv」里那一段的零点。
    int64_t timestamp = 0;
    int32_t channel = 0;
    int32_t unit = 0;
    float peak_uv = 0.0f;
    int32_t segment = 1;
    int32_t run = 1;
    int32_t span = 0;           // 第几段连续数据；丢块或重新采集后加一，间隔不跨段计算
    int64_t exposure = 0;       // 到这一块为止本段已分选的样本数，发放率分母用
    float sigma_uv = 0.0f;      // 当时该通道的噪声 σ
    float threshold_uv = 0.0f;
    bool bad = false;           // 当时是否判为坏道
};

class SpikeLog {
public:
    ~SpikeLog() { stop(); }
    // file 由调用方打开（各平台中文路径处理不同），本类接管并负责关闭。
    bool start(std::FILE* file, std::vector<std::string> names, double sample_rate);
    void close_intake();  // 立刻不再收新事件，不等写盘
    void stop();          // 写完剩余数据再返回；盘慢时会等很久，不要在界面线程调用
    void copy_labels(const SpikeLog& from);
    // 登记某一段用的算法，写进汇总表；开始导出前登记过的也有效。
    void label_segment(int segment, const std::string& text);
    // 停止后调用：把汇总表写进 file 并关闭。
    bool write_summary(std::FILE* file) const;
    bool active() const { return active_.load(); }
    bool failed() const { return failed_.load(); }
    int64_t written() const { return written_.load(); }
    int64_t dropped() const { return dropped_.load(); }
    // 每开始一次导出换一个编号，没在导出时为 0。先取编号再整理事件，提交时编号对不上就整块不收，
    // 这样停止那一刻的数据块要么连时长带事件都算，要么都不算。
    int session() const { return session_.load(); }
    // 一个数据块的事件，连同到这一块为止本段已分选的样本数（没有放电的块也要报时长）。
    void push(int session, const std::vector<SpikeRow>& rows, int segment, int64_t samples, int block_len);

private:
    struct Tally {
        int64_t count = 0, first = 0, last = 0, pairs = 0, brief = 0, bad = 0;
        int span = -1;
        int64_t exposure_first = 0, exposure_last = 0;
        double peak = 0.0, sigma = 0.0, threshold = 0.0;
    };
    void loop();
    void tally(const SpikeRow& r);
    std::FILE* file_ = nullptr;
    std::vector<std::string> names_;
    double fs_ = 30000.0;
    std::map<std::tuple<int, int, int>, Tally> tally_;  // 段、通道、单元
    std::map<int, std::string> labels_;
    std::map<int, std::pair<int64_t, int64_t>> exposure_;  // 段 -> 导出期间分选样本数的起止
    std::thread thread_;
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::vector<SpikeRow> pending_;
    bool stop_ = false;
    std::atomic<bool> active_{false};
    std::atomic<int> session_{0};
    int sessions_ = 0;
    std::atomic<bool> failed_{false};
    std::atomic<int64_t> written_{0};
    std::atomic<int64_t> dropped_{0};
    static constexpr size_t kMaxPending = 2000000;
};

}  // namespace app

#endif  // APP_SPIKE_LOG_H
