// 刺激响应页：以某一路数字输入的边沿为 0 点，看全部通道和当前通道在刺激前后的放电。
#ifndef APP_RESPONSE_PANEL_H
#define APP_RESPONSE_PANEL_H

#include <QElapsedTimer>
#include <QWidget>
#include <memory>
#include <vector>

#include "state_store.h"

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;

namespace app {

class Card;
class HistPlot;

// 全部通道 × 时间的响应热图；颜色 = 减去各道自己基线后的发放率。
class ResponseMap : public QWidget {
    Q_OBJECT
public:
    explicit ResponseMap(QWidget* parent = nullptr);
    void set_data(ResponseResult r, std::vector<std::string> names, std::vector<char> bad, double mask_ms, bool sort_by_peak);
    void set_selected(int ch) { selected_ = ch; update(); }
    int channel_at(double y) const;

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    QRectF area() const;
    ResponseResult r_;
    std::vector<std::string> names_;
    std::vector<char> bad_;
    std::vector<int> order_;      // 第几行是哪一道
    std::vector<float> value_;    // 与 counts 同形状，Hz，已减基线
    double mask_ms_ = 0;
    float max_ = 1;
    int selected_ = -1;
};

// 当前通道逐次点阵：每行一次触发。
class TrialPlot : public QWidget {
    Q_OBJECT
public:
    explicit TrialPlot(QWidget* parent = nullptr);
    struct Dot { float ms; int trial; int uid; };
    void set_data(std::vector<Dot> dots, int trials, double pre_ms, double post_ms, double mask_ms);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<Dot> dots_;
    int trials_ = 0;
    double pre_ = 50, post_ = 200, mask_ = 0;
};

class ResponsePanel : public QWidget {
    Q_OBJECT
public:
    explicit ResponsePanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state);
    void set_channel(int ch);
    void refresh();
    ResponseConfig config() const { return cfg_; }

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);
    void triggerChanged(int line, bool rising);

private:
    void apply();
    void update_lines();

    std::shared_ptr<StateStore> state_;
    ResponseConfig cfg_;
    bool auto_line_ = true;       // 还没人手动选过触发线：自动用第一路有边沿的
    int channel_ = 0;
    std::vector<int> lines_;
    QComboBox *line_, *edge_, *window_, *bin_, *unit_;
    QDoubleSpinBox *mask_, *gap_;
    QPushButton* sort_;
    QLabel* status_;
    Card *map_card_, *trial_card_, *psth_card_;
    ResponseMap* map_;
    TrialPlot* trials_;
    HistPlot* psth_;
    QLabel* verdict_;
    QElapsedTimer timer_;
};

}  // namespace app

#endif  // APP_RESPONSE_PANEL_H
