// 电极图（平面）：按真实坐标摆放通道，颜色表示发放率 / 单元数 / 噪声 / 信噪比 / 阻抗。
// 单击选中，双击进单通道。构型表在这里导入，总览页的三维阵列用同一份。
#ifndef APP_MAP_PANEL_H
#define APP_MAP_PANEL_H

#include <QElapsedTimer>
#include <QPointF>
#include <QPointer>
#include <QWidget>
#include <memory>
#include <vector>

#include "channel_map.h"
#include "state_store.h"

class QComboBox;
class QFileDialog;
class QLabel;
class QPushButton;

namespace app {

class MapCanvas : public QWidget {
    Q_OBJECT
public:
    explicit MapCanvas(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    enum Metric { Rate, Units, Noise, Snr, Impedance };
    void set_state(std::shared_ptr<StateStore> state) { state_ = std::move(state); }
    void set_selected(int ch) { selected_ = ch; update(); }
    // impedance_kohm：与通道同序，没测过的为 -1。
    void refresh(const ChannelMap& map, int metric, const std::vector<float>& impedance_kohm);
    float scale_max() const { return max_; }

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    struct Site { int ch; double x, y; QString name; float value; bool bad; bool known; QPointF at; };
    int site_at(const QPointF& pos) const;
    std::shared_ptr<StateStore> state_;
    std::vector<Site> sites_;
    std::vector<std::pair<std::string, double>> wires_;  // 立体构型：丝号和它那一列的横坐标
    std::vector<PortLayout::Board> boards_;  // 没有构型表时，每个端口一块
    double radius_ = 6.0;
    float max_ = 1.0f, mid_ = 0.0f;
    int metric_ = 0;
    int selected_ = -1;
    QString unit_;
    bool real_ = false, deep_ = false;
};

class MapPanel : public QWidget {
    Q_OBJECT
public:
    explicit MapPanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state) { state_ = state; canvas_->set_state(std::move(state)); }
    void set_channel(int ch) { canvas_->set_selected(ch); }
    void set_impedance(std::vector<float> kohm) { impedance_ = std::move(kohm); }
    const ChannelMap& channel_map() const { return map_; }
    void refresh();

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);
    void mapChanged();

private:
    void import_csv();
    void load(const QString& path, bool quiet);
    void update_note();
    std::shared_ptr<StateStore> state_;
    ChannelMap map_;
    MapCanvas* canvas_;
    QComboBox* metric_;
    QPushButton* clear_btn_;
    QLabel* note_;
    QString file_;
    QPointer<QFileDialog> dialog_;
    std::vector<std::string> last_names_;
    std::vector<float> impedance_;
    QElapsedTimer timer_;
};

}  // namespace app

#endif  // APP_MAP_PANEL_H
