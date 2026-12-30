// 单通道页：左边统计，右边连续波形、叠加波形、三维特征，底部每个单元一张小卡（波形 + 自相关 + 质检）。
#ifndef APP_SINGLE_CHANNEL_PANEL_H
#define APP_SINGLE_CHANNEL_PANEL_H

#include <QElapsedTimer>
#include <QWidget>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "state_store.h"

class QHBoxLayout;
class QLabel;
class QScrollArea;
class QToolButton;

namespace app {

class Card;
class FeaturePlot;
class OverlayPlot;
class ScopePlot;

class UnitCard : public QWidget {
    Q_OBJECT
public:
    explicit UnitCard(QWidget* parent = nullptr);
    void set_data(UnitSummary u, int64_t total, std::vector<LabeledWave> waves, std::vector<int> acg, float scale);
    const UnitSummary& unit() const { return u_; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    UnitSummary u_;
    int64_t total_ = 0;
    std::vector<LabeledWave> waves_;
    std::vector<int> acg_;
    float scale_ = 100.0f;
};

class SingleChannelPanel : public QWidget {
    Q_OBJECT
public:
    explicit SingleChannelPanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state) { state_ = std::move(state); mid_.invalidate(); }
    void refresh();
    void set_channel(int ch);
    int channel() const { return channel_; }
    FeaturePlot* feature() const { return feature_; }

signals:
    void thresholdDragged(float uv);

private:
    void refresh_units();
    void place_cards();

    std::shared_ptr<StateStore> state_;
    Card* stats_card_;
    Card* scope_card_;
    ScopePlot* scope_;
    OverlayPlot* overlay_;
    FeaturePlot* feature_;
    QWidget* unit_host_;
    QScrollArea* unit_scroll_;
    QToolButton* keep_btn_;
    QHBoxLayout* unit_row_;
    std::map<std::string, QLabel*> values_;
    std::map<int, UnitCard*> cards_;
    int channel_ = 0;
    QElapsedTimer mid_;
};

}  // namespace app

#endif  // APP_SINGLE_CHANNEL_PANEL_H
