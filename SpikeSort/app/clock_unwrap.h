// 把 RHX 的 32 位样本时间戳展开成连续的 64 位。
// 触发录制的 .rhd 回放时从负数开始；30 kHz 连续采集约 20 小时后
// 按有符号数会变负，约 40 小时回绕。
#ifndef APP_CLOCK_UNWRAP_H
#define APP_CLOCK_UNWRAP_H

#include <cstdint>

namespace app {

class ClockUnwrap {
public:
    // raw：本块首样本的时间戳；n：块长。与上一块首尾相接时顺延，否则按有符号 32 位重新起算。
    int64_t next(uint32_t raw, int n) {
        time_ = have_ && raw == expected_ ? time_ + last_n_ : static_cast<int32_t>(raw);
        have_ = true;
        last_n_ = n;
        expected_ = raw + static_cast<uint32_t>(n);
        return time_;
    }
    void reset() { have_ = false; }

private:
    bool have_ = false;
    int last_n_ = 0;
    uint32_t expected_ = 0;
    int64_t time_ = 0;
};

}  // namespace app

#endif  // APP_CLOCK_UNWRAP_H
