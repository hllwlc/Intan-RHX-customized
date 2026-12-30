// 频谱页：当前通道宽带波形的功率谱和时频图（看工频、低频漂移），以及放电节律谱（看放电有没有节奏）。
#ifndef APP_SPECTRUM_PANEL_H
#define APP_SPECTRUM_PANEL_H

#include <QElapsedTimer>
#include <QImage>
#include <QWidget>
#include <memory>
#include <vector>

#include "state_store.h"

class QComboBox;
class QLabel;

namespace app {

class Card;

// 功率谱曲线，纵轴 dB（相对 1 µV²/Hz）；工频谐波处画竖线。
class PsdPlot : public QWidget {
    Q_OBJECT
public:
    explicit PsdPlot(QWidget* parent = nullptr);
    void set_data(std::vector<float> psd, double fs, double lo, double hi, bool log_x, double mains);
    void set_empty_text(const QString& t) { empty_ = t; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    std::vector<float> psd_;
    double fs_ = 30000, lo_ = 1, hi_ = 500, mains_ = 50;
    bool log_ = false;
    double cursor_ = -1;
    float top_ = 40, bottom_ = -20;
    QString empty_;
};

// 时频图：横轴时间、纵轴频率，新的在右边。
class Waterfall : public QWidget {
    Q_OBJECT
public:
    explicit Waterfall(QWidget* parent = nullptr);
    void push(const std::vector<float>& psd, double fs, double hi_hz, double seconds);
    void set_lag(double columns) { lag_ = columns; update(); }  // 最新一列离「现在」还差几列
    void reset();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QImage image_;
    int head_ = 0, filled_ = 0;
    double lag_ = 0;
    double hi_ = 200, step_s_ = 0.1;
    float top_ = 40;
};

class SpectrumPanel : public QWidget {
    Q_OBJECT
public:
    explicit SpectrumPanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    void set_state(std::shared_ptr<StateStore> state) { state_ = std::move(state); }
    void set_channel(int ch);
    void set_notch(double hz) { notch_ = hz; }
    void refresh();
    float mains_share() const { return share_; }

private:
    std::shared_ptr<StateStore> state_;
    int channel_ = 0;
    double notch_ = 0;
    float share_ = 0;
    int64_t last_t_ = -1;  // 时频图画到哪一刻
    double fall_hz_ = 0;
    int segment_ = -1;
    QComboBox *range_, *mains_;
    QLabel* verdict_;
    Card *psd_card_, *fall_card_, *rhythm_card_;
    PsdPlot *psd_, *rhythm_;
    Waterfall* fall_;
    QElapsedTimer slow_;
};

}  // namespace app

#endif  // APP_SPECTRUM_PANEL_H
