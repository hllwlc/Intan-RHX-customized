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
    void setEnabled(bool on) { enabled_.store(on); }
    bool enabled() const { return enabled_.load(); }

    void setActiveChannels(const std::vector<int>& chans);
    std::vector<int> activeChannels() const;

    std::vector<sorter::WaveformBlock> poll(int max_blocks);
    int64_t dropped() const { return dropped_.load(); }
    void reset_dropped() { dropped_.store(0); }
    double sampleRate() const;
    int numChannels() const { return numChannels_.load(); }
    // RHX 通道 enable 状态（与放大器通道顺序一致）；Worker 每 2s 调 refresh_enabled，实际刷新在 run 线程。
    std::vector<bool> enabledStates() const;
    void refreshEnabled() { enabledDirty_.store(true); }

protected:
    void run() override;

private:
    struct PlanEntry {
        int channelIndex;
        GpuWaveformAddress high;
    };
    void collectAmpChannels();   // 刷新 ampNames_（RHX 放大器通道顺序）
    void collectEnabledStates(); // 仅刷新 enable 状态快照
    void rebuildPlan();          // 仅在 run 线程调用
    void pushBounded(sorter::WaveformBlock&& blk);

    WaveformFifo* fifo_;
    SystemState* state_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> enabled_{false};
    std::atomic<bool> planDirty_{true};
    std::atomic<int> numChannels_{0};

    mutable std::mutex selMtx_;
    std::vector<int> selection_;

    std::vector<std::string> ampNames_;   // 仅 run 线程/构造期访问
    std::vector<PlanEntry> plan_;
    int blocksPerRead_ = 1;  // 128 样本/块，与独立程序 RhxClient 一致，保证阈值重估/预热节奏对齐

    mutable std::mutex enMtx_;
    std::vector<bool> channelEnabled_;
    std::atomic<bool> enabledDirty_{false};

    mutable std::mutex qMtx_;
    std::deque<sorter::WaveformBlock> queue_;
    std::atomic<int64_t> dropped_{0};
    static constexpr size_t kMaxBlocks = 512;  // 与独立程序 RhxClient 接收缓冲一致
};

}  // namespace spikesort

#endif  // SPIKESORT_SORTERDATATHREAD_H
