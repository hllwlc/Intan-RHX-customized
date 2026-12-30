// 电极图：按真实坐标摆放通道，颜色表示发放率 / 单元数 / 噪声 / 信噪比，双击进单通道。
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
    void refresh(const ChannelMap& map, int metric);

signals:
    void channelActivated(int ch);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    struct Site { int ch; double x, y; QString name; float value; bool bad; QPointF at; };
    int site_at(const QPointF& pos) const;
    std::shared_ptr<StateStore> state_;
    std::vector<Site> sites_;
    double radius_ = 6.0;
    float max_ = 1.0f;
    QString unit_;
    bool real_ = false;
};

class MapPanel : public QWidget {
    Q_OBJECT
public:
    explicit MapPanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void refresh();

signals:
    void channelActivated(int ch);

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
    int last_n_ = -1;
    QElapsedTimer timer_;
};

}  // namespace app

#endif  // APP_MAP_PANEL_H
