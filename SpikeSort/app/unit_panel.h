// 单元分析页：当前通道每个单元的自相关、两两互相关、间隔直方图，以及幅值随时间的变化。
#ifndef APP_UNIT_PANEL_H
#define APP_UNIT_PANEL_H

#include <QElapsedTimer>
#include <QWidget>
#include <memory>
#include <vector>

#include "state_store.h"

class QButtonGroup;
class QComboBox;
class QGridLayout;
class QLabel;

namespace app {

class Card;
class HistPlot;

// 幅值—时间散点：看单元稳不稳、有没有慢慢变小或跳变。
class DriftPlot : public QWidget {
    Q_OBJECT
public:
    explicit DriftPlot(QWidget* parent = nullptr);
    void set_data(std::vector<SpikeMark> marks, int64_t now, double fs, float threshold);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<SpikeMark> marks_;
    int64_t now_ = 0;
    double fs_ = 30000.0;
    float threshold_ = 0.0f;
};

class UnitPanel : public QWidget {
    Q_OBJECT
public:
    explicit UnitPanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state) { state_ = std::move(state); timer_.invalidate(); }
    void set_channel(int ch) { channel_ = ch; timer_.invalidate(); }
    void refresh();
    const std::vector<int>& shown_units() const { return units_; }

    static constexpr int kMaxUnits = 4;  // 一屏最多 4×4，再多看不清

private:
    void rebuild_grid();

    std::shared_ptr<StateStore> state_;
    int channel_ = 0;
    std::vector<int> units_;
    Card* matrix_card_;
    Card* isi_card_;
    Card* drift_card_;
    QGridLayout* grid_;
    QWidget* grid_host_;
    QLabel* guide_ = nullptr;
    std::vector<HistPlot*> cells_;
    std::vector<HistPlot*> isi_;
    DriftPlot* drift_;
    QComboBox *window_combo_, *isi_combo_;
    QElapsedTimer timer_;
};

}  // namespace app

#endif  // APP_UNIT_PANEL_H
