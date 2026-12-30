// 仪表盘用的小部件：卡片、关键数字、状态灯、导航按钮，以及发光贴图。
#ifndef APP_HUD_H
#define APP_HUD_H

#include <QAbstractButton>
#include <QColor>
#include <QFrame>
#include <QPixmap>
#include <QString>
#include <QVector>
#include <QWidget>
#include <string>
#include <vector>

class QHBoxLayout;
class QLabel;
class QPainter;
class QVBoxLayout;

namespace app {

// 带标题的卡片；四角有短折线，标题行右侧可以放控件。
class Card : public QFrame {
    Q_OBJECT
public:
    explicit Card(const QString& title, QWidget* parent = nullptr);
    void set_title(const QString& text);
    void set_note(const QString& text);  // 标题后面的灰字说明
    QHBoxLayout* header() const { return header_; }
    QVBoxLayout* body() const { return body_; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QLabel* title_;
    QLabel* note_;
    QHBoxLayout* header_;
    QVBoxLayout* body_;
};

// 关键数字：小标题、大数字、单位、一行说明，底部可带一条最近走势。
class KpiTile : public QWidget {
    Q_OBJECT
public:
    enum class Tone { Normal, Good, Warn, Bad };
    explicit KpiTile(const QString& label, QWidget* parent = nullptr);
    void set(const QString& value, const QString& unit, const QString& sub, Tone tone = Tone::Normal);
    void set_trend(QVector<float> v) { trend_ = std::move(v); update(); }
    QString value() const { return value_; }
    QSize sizeHint() const override { return {170, 78}; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QString label_, value_ = QStringLiteral("—"), unit_, sub_;
    Tone tone_ = Tone::Normal;
    QVector<float> trend_;
};

// 采集 / 录音状态：颜色、图形、文字三重区分。
class StatusLamp : public QWidget {
    Q_OBJECT
public:
    enum class State { Stopped, Running, Armed, Recording, Frozen };
    explicit StatusLamp(QWidget* parent = nullptr);
    void set(State s, const QString& text, const QString& detail);
    State state() const { return state_; }
    QString text() const { return text_; }
    QSize sizeHint() const override { return {188, 42}; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    State state_ = State::Stopped;
    QString text_, detail_;
};

// 左侧导航按钮，图标直接画出来，不依赖图片。
class NavButton : public QAbstractButton {
    Q_OBJECT
public:
    enum class Icon { Overview, Grid, Rows, Single, Raster, Map, Units, Response, Spectrum };
    NavButton(Icon icon, const QString& text, QWidget* parent = nullptr);
    QSize sizeHint() const override { return {78, 58}; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override { update(); QAbstractButton::enterEvent(event); }
    void leaveEvent(QEvent* event) override { update(); QAbstractButton::leaveEvent(event); }

private:
    Icon icon_;
};

namespace hud {
// 径向渐变的光斑（预乘透明），边长 2*radius。
QPixmap glow(const QColor& c, int radius);
// 图表里的居中提示字。
void placeholder(QPainter& p, const QRectF& r, const QString& text);
// 纵轴通道名：放得下就逐道标（或隔几道标），放不下只标端口字母；端口之间画细线。
void channel_axis(QPainter& p, const QRectF& area, const std::vector<std::string>& names, int first, int count);
// 1、2、2.5、5 × 10^n 的整齐刻度间隔。
double nice_step(double span, int want);
// 12.3 万、4,567 这类易读写法。
QString compact(double v);
QString duration(double seconds);  // 00:03:21
}  // namespace hud

}  // namespace app

#endif  // APP_HUD_H
