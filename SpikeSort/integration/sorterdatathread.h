// RHX 内嵌分选读线程：WaveformFifo::ReaderSorter -> µV WaveformBlock(C,T) -> 有界队列。
// 红线：拷贝完立即 freeOldData（绝不阻塞 FIFO）；队列满丢最旧（绝不反压）；
// 模块停用时仍 dummy-drain，避免 ReaderSorter 游标钉住 freeWords 导致 45s 溢出。
#ifndef SPIKESORT_SORTERDATATHREAD_H
#define SPIKESORT_SORTERDATATHREAD_H

#include <QThread>

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "clock_unwrap.h"
#include "sorter/types.h"
#include "systemstate.h"
#include "waveformfifo.h"

namespace spikesort {

class SorterDataThread : public QThread {
    Q_OBJECT
public:
    SorterDataThread(WaveformFifo* fifo, SystemState* state, QObject* parent = nullptr);
    ~SorterDataThread() override;

    void stopThread();
    void setEnabled(bool on);
    bool enabled() const { return enabled_.load(); }

    // 重新扫描头台后由界面线程调用：重建通道名与缓冲地址。读线程自己不碰 signalSources。
    void refreshLayout();
    int layoutVersion() const { return layoutVersion_.load(); }
    std::vector<std::string> channelNames() const;

    std::vector<sorter::WaveformBlock> poll(int max_blocks);
    int queued() const;
    int64_t dropped() const { return dropped_.load(); }
    void reset_dropped() { dropped_.store(0); }
    double sampleRate() const { return sampleRate_.load(); }
    int numChannels() const { return numChannels_.load(); }
    // 关注通道：它的宽带波形随块捎带出去，供频谱页用。
    void setFocusChannel(int ch) { focus_.store(ch); }

protected:
    void run() override;

private:
    struct PlanEntry {
        int channelIndex;
        GpuWaveformAddress high;
        GpuWaveformAddress wide;
    };
    void pushBounded(sorter::WaveformBlock&& blk);

    WaveformFifo* fifo_;
    SystemState* state_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> enabled_{false};
    std::atomic<int> numChannels_{0};
    std::atomic<int> layoutVersion_{0};
    std::atomic<double> sampleRate_{30000.0};

    app::ClockUnwrap clock_;  // 仅读线程访问

    mutable std::mutex planMtx_;
    std::vector<std::string> ampNames_;  // RHX 放大器通道原生名，如 A-000
    std::vector<PlanEntry> plan_;
    const uint16_t* digitalIn_ = nullptr;
    std::atomic<int> focus_{0};

    mutable std::mutex qMtx_;
    std::deque<sorter::WaveformBlock> queue_;
    std::atomic<int64_t> dropped_{0};
    static constexpr size_t kMaxBlocks = 512;  // 与独立程序 RhxClient 接收缓冲一致
};

}  // namespace spikesort

#endif  // SPIKESORT_SORTERDATATHREAD_H
