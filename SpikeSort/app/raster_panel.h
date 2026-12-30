// 点阵图：横轴时间、纵轴所有通道，每次放电一个点；静默通道保留空行，坏道标灰。
#ifndef APP_RASTER_PANEL_H
#define APP_RASTER_PANEL_H

#include <QElapsedTimer>
#include <QImage>
#include <QWidget>
#include <memory>

#include "state_store.h"

class QCheckBox;
class QComboBox;
class QLabel;

namespace app {

class RasterCanvas : public QWidget {
    Q_OBJECT
public:
    explicit RasterCanvas(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state) { state_ = std::move(state); }
    void set_selected(int ch) { selected_ = ch; update(); }
    void set_options(double seconds, int per_page, int page, bool by_unit);
    int pages() const;
    void refresh();

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    int channel_at(double y) const;
    void draw_rates(int first, int count);  // 长时间窗：每格 0.5 秒的发放率热图
    void range(int& first, int& count) const;
    std::shared_ptr<StateStore> state_;
    QImage image_;
    std::vector<std::string> names_;
    std::vector<char> bad_;
    double seconds_ = 10.0;
    double kept_ = 0.0;  // 实际有数据的秒数
    int per_page_ = 0;  // 0 = 全部
    int page_ = 0;
    bool by_unit_ = true;
    int selected_ = -1;
    float rate_max_ = 0.0f;  // 热图上限，0 表示当前画的是点阵
};

class RasterPanel : public QWidget {
    Q_OBJECT
public:
    explicit RasterPanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state) { state_ = state; canvas_->set_state(std::move(state)); timer_.invalidate(); }
    void set_channel(int ch) { canvas_->set_selected(ch); }
    void refresh();

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

private:
    void apply();
    std::shared_ptr<StateStore> state_;
    RasterCanvas* canvas_;
    QComboBox* time_combo_;
    QComboBox* size_combo_;
    QCheckBox* unit_check_;
    QLabel *page_label_, *legend_;
    int page_ = 0;
    QElapsedTimer timer_;
};

}  // namespace app

#endif  // APP_RASTER_PANEL_H
