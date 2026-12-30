#include "spike_log.h"

#include <chrono>
#include <cmath>

#include "state_store.h"

namespace app {

bool SpikeLog::start(std::FILE* file, std::vector<std::string> names, double sample_rate) {
    stop();
    if (!file) return false;
    file_ = file;
    names_ = std::move(names);
    fs_ = sample_rate > 0 ? sample_rate : 30000.0;
    written_ = dropped_ = 0;
    failed_ = false;
    stop_ = false;
    pending_.clear();
    tally_.clear();
    exposure_.clear();
    if (std::fputs("\xEF\xBB\xBF" "run,segment,rhx_timestamp,time_s,channel,unit,peak_uV\n", file_) < 0) failed_ = true;
    active_ = true;
    session_ = ++sessions_;
    thread_ = std::thread([this] { loop(); });
    return true;
}

void SpikeLog::close_intake() {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        session_ = 0;  // 先关收件口，再把已收下的写完
        active_ = false;
        stop_ = true;
    }
    cv_.notify_all();
}

void SpikeLog::copy_labels(const SpikeLog& from) {
    std::scoped_lock lk(mtx_, from.mtx_);
    labels_ = from.labels_;
}

void SpikeLog::stop() {
    close_intake();
    if (thread_.joinable()) thread_.join();
}

void SpikeLog::push(int session, const std::vector<SpikeRow>& rows, int segment, int64_t samples, int block_len) {
    if (session == 0) return;
    std::lock_guard<std::mutex> lk(mtx_);
    if (session != session_) return;
    exposure_.try_emplace(segment, samples - block_len, samples).first->second.second = samples;
    if (pending_.size() + rows.size() > kMaxPending) {
        dropped_ += static_cast<int64_t>(rows.size());
        return;
    }
    pending_.insert(pending_.end(), rows.begin(), rows.end());
}

void SpikeLog::label_segment(int segment, const std::string& text) {
    std::lock_guard<std::mutex> lk(mtx_);
    labels_[segment] = text;
}

void SpikeLog::tally(const SpikeRow& r) {
    Tally& t = tally_[{r.segment, r.channel, r.unit}];
    const int64_t dt = r.timestamp - t.last;
    if (t.count > 0 && t.span == r.span && dt > 0) {  // 与界面同一规则：不跨断点
        ++t.pairs;
        if (dt < static_cast<int64_t>(0.002 * fs_)) ++t.brief;
    }
    if (t.count == 0) { t.first = r.timestamp; t.exposure_first = r.exposure; }
    t.exposure_last = r.exposure;
    t.last = r.timestamp;
    t.span = r.span;
    ++t.count;
    t.peak += r.peak_uv;
    t.sigma += r.sigma_uv;
    t.threshold += r.threshold_uv;
    t.bad += r.bad;
}

bool SpikeLog::write_summary(std::FILE* file) const {
    if (!file) return false;
    bool ok = std::fputs("\xEF\xBB\xBF" "段号,算法,通道,单元,峰数,首峰s,末峰s,平均发放率Hz,平均波谷uV,平均噪声sigma_uV,信噪比,平均阈值uV,"
                         "间隔小于2ms,间隔总数,短间隔比,评定(按导出期间平均)\n", file) >= 0;
    for (const auto& kv : tally_) {
        const auto& [segment, channel, unit] = kv.first;
        const Tally& t = kv.second;
        const double n = static_cast<double>(t.count), sigma = t.sigma / n;
        UnitEvidence e;
        e.bad = 2 * t.bad > t.count;
        e.count = t.count;
        e.snr = sigma > 1e-6 ? static_cast<float>(std::fabs(t.peak / n) / sigma) : 0.0f;
        e.threshold_sigmas = sigma > 1e-6 ? static_cast<float>(std::fabs(t.threshold / n) / sigma) : 0.0f;
        // 与界面同一口径：从首峰到本段结束实际分选过的时长，静默计入、丢块不计。
        // 未归类（0 号）不是一个单元，没有「首次出现」一说，按整个导出时段算。
        const auto total = exposure_.find(segment);
        const int64_t end = total == exposure_.end() ? t.exposure_last : total->second.second;
        const int64_t begin = unit > 0 || total == exposure_.end() ? t.exposure_first : total->second.first;
        const double seconds = (end - begin) / fs_;
        e.rate_hz = seconds > 0.1 ? static_cast<float>((unit > 0 ? t.count - 1 : t.count) / seconds) : 0.0f;
        e.isi_pairs = t.pairs;
        e.isi_short = t.brief;
        float ratio = -1.0f;
        const UnitGrade g = grade_unit(e, ratio);
        const auto label = labels_.find(segment);
        const char* name = channel >= 0 && channel < static_cast<int>(names_.size()) ? names_[channel].c_str() : "?";
        ok = std::fprintf(file, "%d,%s,%s,%d,%lld,%.3f,%.3f,%.3f,%.2f,%.3f,%.2f,%.2f,%lld,%lld,", segment,
                          label == labels_.end() ? "" : label->second.c_str(), name, unit,
                          static_cast<long long>(t.count), t.first / fs_, t.last / fs_, e.rate_hz, t.peak / n, sigma,
                          e.snr, t.threshold / n, static_cast<long long>(t.brief), static_cast<long long>(t.pairs)) > 0 && ok;
        if (ratio >= 0) ok = std::fprintf(file, "%.3f", ratio) > 0 && ok;
        ok = std::fprintf(file, ",%s\n", unit == 0 ? "未归类" : grade_text(g)) > 0 && ok;
    }
    return std::fclose(file) == 0 && ok;
}

void SpikeLog::loop() {
    std::vector<SpikeRow> batch;
    for (;;) {
        bool last;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait_for(lk, std::chrono::milliseconds(200), [this] { return stop_; });
            batch.swap(pending_);
            last = stop_;
        }
        for (const auto& r : batch) {
            const char* name = r.channel >= 0 && r.channel < static_cast<int>(names_.size())
                                   ? names_[r.channel].c_str() : "?";
            if (std::fprintf(file_, "%d,%d,%lld,%.6f,%s,%d,%.2f\n", r.run, r.segment,
                             static_cast<long long>(r.timestamp), r.timestamp / fs_, name, r.unit,
                             r.peak_uv) < 0) failed_ = true;
            else { ++written_; tally(r); }
        }
        if (!batch.empty() && std::fflush(file_) != 0) failed_ = true;
        batch.clear();
        if (last) break;
    }
    if (std::fclose(file_) != 0) failed_ = true;
    file_ = nullptr;
}

}  // namespace app
