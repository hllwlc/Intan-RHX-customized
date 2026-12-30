// 总览页：关键数字、三维电极阵列、滚动点阵、当前通道细节和活跃榜放在一屏，点哪里都切到同一个「当前通道」。
#ifndef APP_OVERVIEW_PANEL_H
#define APP_OVERVIEW_PANEL_H

#include <QElapsedTimer>
#include <QWidget>
#include <memory>
#include <vector>

#include "channel_map.h"
#include "state_store.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QComboBox;

namespace app {

class ArrayScene;
class Card;
class FeaturePlot;
class KpiTile;
class LiveRaster;
class OverlayPlot;
class ScopePlot;

// 当前通道的单元清单：形状 + 颜色 + 编号，发放率、信噪比、短间隔和评定。
class UnitTable : public QWidget {
    Q_OBJECT
public:
    explicit UnitTable(QWidget* parent = nullptr);
    void set_units(std::vector<UnitSummary> units, bool bad);
    QSize sizeHint() const override { return {320, 118}; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<UnitSummary> units_;
    bool bad_ = false;
};

// 活跃榜：最近 2 秒发放率最高的好道，带最近 30 秒走势；单击选中。
class ActivityList : public QWidget {
    Q_OBJECT
public:
    struct Row { int ch = 0; QString name; float rate = 0; int units = 0; std::vector<float> trend; };
    explicit ActivityList(QWidget* parent = nullptr);
    void set_rows(std::vector<Row> rows);
    void set_selected(int ch) { selected_ = ch; update(); }
    int visible_rows() const;
    const std::vector<Row>& rows() const { return rows_; }

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    int row_at(double y) const;
    std::vector<Row> rows_;
    int selected_ = -1;
};

class OverviewPanel : public QWidget {
    Q_OBJECT
public:
    explicit OverviewPanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state);
    void set_channel(int ch);
    void set_map(const ChannelMap& map);
    void set_trigger(int line, bool rising);
    void set_health(double latency_ms, int queued, qint64 dropped);
    void refresh();
    ArrayScene* scene() const { return scene_; }
    LiveRaster* raster() const { return raster_; }

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);
    void thresholdDragged(float uv);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void rebuild_channels();
    void refresh_numbers(const Numbers& n);

    std::shared_ptr<StateStore> state_;
    ChannelMap map_;
    std::vector<std::string> names_;
    int channel_ = 0;

    KpiTile *rate_, *active_, *units_, *noise_, *bad_, *health_;
    ArrayScene* scene_;
    LiveRaster* raster_;
    Card* focus_;
    Card* list_card_;
    ScopePlot* scope_;
    OverlayPlot* overlay_;
    FeaturePlot* feature_;
    UnitTable* table_;
    ActivityList* list_;
    QToolButton *orbit_btn_, *top_btn_, *reset_btn_;
    QComboBox* window_combo_;

    QString health_text_;
    qint64 dropped_ = 0;
    QElapsedTimer mid_;
    uint64_t shown_version_ = 0;
};

}  // namespace app

#endif  // APP_OVERVIEW_PANEL_H
