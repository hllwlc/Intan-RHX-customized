// 滚动点阵：上方是群体发放曲线，下方每行一道、每次放电一条短线，新的在右边。
// 只画新到的事件，旧的留在环形图像里，1024 道也不用每帧重画。
#ifndef APP_LIVE_RASTER_H
#define APP_LIVE_RASTER_H

#include <QImage>
#include <QWidget>
#include <memory>
#include <string>
#include <vector>

#include "state_store.h"

namespace app {

class LiveRaster : public QWidget {
    Q_OBJECT
public:
    explicit LiveRaster(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state);
    void set_window(double seconds);
    void set_by_unit(bool on);
    void set_trigger(int line, bool rising);  // 叠加触发时刻；line < 0 不画
    void set_selected(int ch) { selected_ = ch; update(); }
    void add_record_mark(int64_t t) { records_.push_back(t); }  // 自动录在这一刻触发
    void clear_record_marks() { records_.clear(); }
    void refresh();
    double window() const { return seconds_; }

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    QRectF raster_area() const;
    int channel_at(double y) const;
    void rebuild();
    void clear_columns(int64_t from, int64_t to);
    void plot(const std::vector<RasterEvent>& events);

    std::shared_ptr<StateStore> state_;
    QImage ring_;
    double px_per_sample_ = 0.0;
    int64_t last_col_ = -1;      // 已推进到的最新一列（全局编号）
    uint64_t cursor_ = 0;
    int64_t t_end_ = 0;
    int64_t t_from_ = 0;         // 早于此刻没有数据
    int run_segment_ = -1;
    double seconds_ = 10.0;
    bool by_unit_ = true;
    int trig_line_ = -1;
    bool trig_rising_ = true;
    int selected_ = -1;
    std::vector<int64_t> triggers_, records_;
    std::vector<std::string> names_;
    std::vector<char> bad_;
    std::vector<uint32_t> pop_;
    int64_t pop_end_ = 0;
    float pop_max_ = 1.0f;
};

}  // namespace app

#endif  // APP_LIVE_RASTER_H
