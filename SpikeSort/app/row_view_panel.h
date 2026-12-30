// 逐通道页：左边全通道热图选道，右边每道一行——连续波形、叠加波形、三维特征、单元清单，同一时刻对着看。
#ifndef APP_ROW_VIEW_PANEL_H
#define APP_ROW_VIEW_PANEL_H

#include <QElapsedTimer>
#include <QWidget>
#include <memory>
#include <set>
#include <utility>
#include <QRectF>
#include <string>
#include <vector>

#include "state_store.h"

class QButtonGroup;
class QLabel;
class QScrollArea;
class QVBoxLayout;

namespace app {

class Card;
class FeaturePlot;
class OverlayPlot;
class ScopePlot;
class UnitTable;

class HeatmapCanvas : public QWidget {
    Q_OBJECT
public:
    explicit HeatmapCanvas(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state) { state_ = std::move(state); }
    void refresh();
    void set_active(const std::vector<int>& chans);  // 右侧正在显示的通道，描边标出

signals:
    void channelClicked(int ch, bool shift);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void place_cells();
    int channel_at(const QPoint& pos) const;
    std::shared_ptr<StateStore> state_;
    std::set<int> active_;
    std::vector<float> rates_;
    std::vector<int> units_;
    std::vector<char> bad_;
    std::vector<std::string> names_;
    std::vector<QString> labels_;
    std::vector<QRectF> cells_;                      // 每道的格子
    std::vector<std::pair<QString, QRectF>> ports_;  // 端口字母写在哪
};

class ChannelRow : public QWidget {
    Q_OBJECT
public:
    explicit ChannelRow(QWidget* parent = nullptr);
    void set_channel(int ch) { channel_ = ch; }
    int channel() const { return channel_; }
    void refresh(const StateStore& state);

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    int channel_ = 0;
    Card* card_;
    ScopePlot* scope_;
    OverlayPlot* overlay_;
    FeaturePlot* feature_;
    UnitTable* table_;
};

class RowViewPanel : public QWidget {
    Q_OBJECT
public:
    enum class Filter { First, Active, Sorted, Good, Starred, Picked };
    explicit RowViewPanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state);
    void set_starred(std::vector<int> chans);
    void set_filter(Filter f);
    void refresh();
    const std::vector<int>& shown() const { return shown_; }
    QString hint() const;

    static constexpr int kMaxRows = 24;

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

private:
    void pick(int ch, bool only);
    void apply_filter();

    std::shared_ptr<StateStore> state_;
    HeatmapCanvas* heatmap_;
    Card* heat_card_;
    QScrollArea* scroll_;
    QWidget* host_;
    QVBoxLayout* list_;
    QLabel* hint_;
    QLabel* empty_;
    QButtonGroup* buttons_;
    std::vector<ChannelRow*> rows_;
    Filter filter_ = Filter::Active;
    std::vector<int> picked_, starred_, shown_;
    std::vector<std::string> names_;
    QElapsedTimer timer_, rank_timer_;
    size_t turn_ = 0;  // 轮到哪一行刷新
};

}  // namespace app

#endif  // APP_ROW_VIEW_PANEL_H
