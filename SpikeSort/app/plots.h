// 单通道相关的图：示波条、叠加波形、三维特征、柱状图。总览页和各详细页共用。
#ifndef APP_PLOTS_H
#define APP_PLOTS_H

#include <QColor>
#include <QElapsedTimer>
#include <QPointF>
#include <QWidget>
#include <map>
#include <vector>

#include "state_store.h"

class QPainter;

namespace app {

// 单元的固定形状：U1 圆、U2 方、U3 上三角、U4 菱形、U5 星、U6 下三角、U7 十字、U8 六边形，之后循环。
void draw_unit_marker(QPainter& p, int uid, const QPointF& at, double r, const QColor& c);

// 不小于 v 的整齐量程（µV）。
float nice_scale(float v);

// 连续波形，按像素取最大最小值画包络，一个峰都不会漏；检出的峰按单元上色并在下方标形状。
class ScopePlot : public QWidget {
    Q_OBJECT
public:
    explicit ScopePlot(QWidget* parent = nullptr);
    void set_data(ScopeData d);
    int marks() const { return static_cast<int>(data_.marks.size()); }
    // 允许按住阈值线上下拖；松手时发 thresholdDragged，由主窗口去改阈值。
    void set_threshold_editable(bool on) { editable_ = on; setMouseTracking(on); }

signals:
    void thresholdDragged(float uv);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    QRectF area() const;
    bool near_threshold(const QPointF& at) const;
    ScopeData data_;
    bool editable_ = false, dragging_ = false;
    float drag_uv_ = 0.0f;
    float scale_ = 50.0f;  // 量程
    int small_ = 0;        // 连续多少帧用不满当前量程
};

// 叠加波形：新到的亮、旧的渐暗；每个单元另画一条粗的平均波形并标编号。
class OverlayPlot : public QWidget {
    Q_OBJECT
public:
    explicit OverlayPlot(QWidget* parent = nullptr);
    // now：最近一块末尾的 RHX 时间戳，与 LabeledWave::timestamp 同一时钟。
    void set_waves(std::vector<LabeledWave> waves, int64_t now, double fs);
    void set_threshold(float t) { threshold_ = t; }
    void set_title(const QString& t) { title_ = t; }
    // 把此刻各单元的平均波形留成虚线，和后面的对着看（给药、挪电极、刺激前后）。
    void keep_reference(const QString& label);
    void clear_reference();
    bool has_reference() const { return !reference_.empty(); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<LabeledWave> waves_;
    std::map<int, std::vector<double>> means_, reference_;
    QString reference_at_;
    QString title_;
    int64_t now_ = 0;
    double fs_ = 30000.0;
    float threshold_ = -50.0f;
};

class FeaturePlot : public QWidget {
    Q_OBJECT
public:
    explicit FeaturePlot(QWidget* parent = nullptr);
    void set_waves(std::vector<LabeledWave> waves);
    void set_title(const QString& t) { title_ = t; }
    float yaw() const { return yaw_; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    static constexpr float kYaw = 0.6f, kPitch = 0.42f;
    float yaw_ = kYaw, pitch_ = kPitch, zoom_ = 1.0f;
    QPointF last_;
    std::vector<LabeledWave> waves_;
    QString title_;
};

// 柱状图：间隔直方图、自相关、互相关、刺激响应都用它。
class HistPlot : public QWidget {
    Q_OBJECT
public:
    explicit HistPlot(QWidget* parent = nullptr);
    struct Data {
        QString title, x_label, empty_text;
        std::vector<float> y;
        double x0 = 0.0, x1 = 1.0;        // 第一格左端、最后一格右端
        QColor color = QColor("#65f4da");
        double mark_x = 1e18;             // 竖虚线（如 0 ms、2 ms 不应期）
        double shade_x0 = 0, shade_x1 = 0;  // 斜纹遮挡区（如刺激伪迹）
        QString y_unit;
        float level = -1.0f;              // 横虚线（如基线），<0 不画
    };
    void set_data(Data d) { d_ = std::move(d); update(); }
    const Data& data() const { return d_; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    Data d_;
};

}  // namespace app

#endif  // APP_PLOTS_H
