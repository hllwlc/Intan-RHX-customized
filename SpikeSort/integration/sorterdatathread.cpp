#include "sorterdatathread.h"

#include "signalsources.h"
#include "channel.h"

namespace spikesort {

SorterDataThread::SorterDataThread(WaveformFifo* fifo, SystemState* state, QObject* parent)
    : QThread(parent), fifo_(fifo), state_(state) {
    refreshLayout();
}

SorterDataThread::~SorterDataThread() {
    stopThread();
    wait();
}

void SorterDataThread::stopThread() {
    stop_.store(true);
}

void SorterDataThread::setEnabled(bool on) {
    if (on) {
        std::lock_guard<std::mutex> lk(qMtx_);
        queue_.clear();  // 上次停用时剩下的旧块不混进新会话
    }
    enabled_.store(on);
}

void SorterDataThread::refreshLayout() {
    std::vector<std::string> names;
    std::vector<PlanEntry> plan;
    SignalSources* ss = state_->signalSources;
    for (int g = 0; g < ss->numGroups(); ++g) {
        SignalGroup* grp = ss->groupByIndex(g);
        for (int c = 0; c < grp->numChannels(); ++c) {
            Channel* ch = grp->channelByIndex(c);
            if (ch->getSignalType() != AmplifierSignal) continue;
            const std::string name = ch->getNativeNameString();
            const GpuWaveformAddress addr = fifo_->getGpuWaveformAddress(name + "|HIGH");
            if (addr.waveformIndex >= 0) plan.push_back({static_cast<int>(names.size()), addr, fifo_->getGpuWaveformAddress(name + "|WIDE")});
            names.push_back(name);
        }
    }
    sampleRate_.store(state_->sampleRate->getNumericValue());
    {
        std::lock_guard<std::mutex> lk(planMtx_);
        ampNames_ = std::move(names);
        plan_ = std::move(plan);
        digitalIn_ = fifo_->getDigitalWaveformPointer("DIGITAL-IN-WORD");
        numChannels_.store(static_cast<int>(ampNames_.size()));
        layoutVersion_.fetch_add(1);  // 和读取计划一起换，块上记的版本才对得上
    }
}

std::vector<std::string> SorterDataThread::channelNames() const {
    std::lock_guard<std::mutex> lk(planMtx_);
    return ampNames_;
}

void SorterDataThread::pushBounded(sorter::WaveformBlock&& blk) {
    std::lock_guard<std::mutex> lk(qMtx_);
    if (queue_.size() >= kMaxBlocks) {
        queue_.pop_front();
        dropped_.fetch_add(1);
    }
    queue_.push_back(std::move(blk));
}

int SorterDataThread::queued() const {
    std::lock_guard<std::mutex> lk(qMtx_);
    return static_cast<int>(queue_.size());
}

std::vector<sorter::WaveformBlock> SorterDataThread::poll(int max_blocks) {
    std::lock_guard<std::mutex> lk(qMtx_);
    std::vector<sorter::WaveformBlock> out;
    while (static_cast<int>(out.size()) < max_blocks && !queue_.empty()) {
        out.push_back(std::move(queue_.front()));
        queue_.pop_front();
    }
    return out;
}

void SorterDataThread::run() {
    const int n = FramesPerBlock;  // 128 样本/块，与独立程序 RhxClient 一致
    std::vector<uint16_t> tmp(n);
    while (!stop_.load()) {
        std::unique_lock<std::recursive_mutex> reading(fifo_->sorterReaderMutex);  // 从申请到释放期间，停采、清空和重扫都要等
        if (!fifo_->requestReadNewData(WaveformFifo::ReaderSorter, n)) {
            reading.unlock();
            QThread::msleep(2);
            continue;
        }
        if (!enabled_.load()) {
            // 停用：dummy-drain，保持 ReaderSorter 游标推进，FIFO 不被钉住。
            fifo_->freeOldData(WaveformFifo::ReaderSorter);
            continue;
        }
        sorter::WaveformBlock blk;
        uint32_t first = 0;
        {
            std::lock_guard<std::mutex> lk(planMtx_);
            blk.num_channels = static_cast<int>(plan_.size());
            blk.block_len = n;
            blk.layout = layoutVersion_.load();
            blk.run = fifo_->getRunNumber();
            blk.sample_rate_hz = sampleRate();
            const uint32_t raw = fifo_->getTimeStamp(WaveformFifo::ReaderSorter, 0);
            first = raw;
            blk.timestamp_start = clock_.next(raw, n);
            blk.channel_indices.resize(plan_.size());
            blk.samples_uv.resize(plan_.size() * static_cast<size_t>(n));
            for (size_t c = 0; c < plan_.size(); ++c) {
                blk.channel_indices[c] = plan_[c].channelIndex;
                fifo_->copyGpuAmplifierDataRaw(WaveformFifo::ReaderSorter, tmp.data(), plan_[c].high, 0, n);
                float* row = blk.row(static_cast<int>(c));
                for (int i = 0; i < n; ++i)
                    row[i] = (static_cast<float>(tmp[i]) - 32768.0f) * 0.195f;
                if (plan_[c].channelIndex != focus_.load() || plan_[c].wide.waveformIndex < 0) continue;
                fifo_->copyGpuAmplifierDataRaw(WaveformFifo::ReaderSorter, tmp.data(), plan_[c].wide, 0, n);
                blk.wide_channel = plan_[c].channelIndex;
                blk.wide_uv.resize(n);
                for (int i = 0; i < n; ++i) blk.wide_uv[i] = (static_cast<float>(tmp[i]) - 32768.0f) * 0.195f;
            }
            if (digitalIn_) {
                blk.digital_in.resize(n);
                fifo_->copyDigitalData(WaveformFifo::ReaderSorter, blk.digital_in.data(), digitalIn_, 0, n);
            }
        }
        // 停采时 RHX 主线程会同时推进各读者游标；首尾时间戳对不上说明这一块不完整，丢掉。
        const uint32_t last = fifo_->getTimeStamp(WaveformFifo::ReaderSorter, n - 1);
        fifo_->freeOldData(WaveformFifo::ReaderSorter);  // 先释放，再入队
        reading.unlock();
        if (last - first == static_cast<uint32_t>(n - 1)) pushBounded(std::move(blk));
        else clock_.reset();
    }
}

}  // namespace spikesort
