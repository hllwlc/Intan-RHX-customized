#include "raster_panel.h"
#include "theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace app {

namespace {
constexpr int kLeft = 58, kRight = 8, kTop = 6, kBottom = 26;
}

RasterCanvas::RasterCanvas(std::shared_ptr<StateStore> state, QWidget* parent)
    : QWidget(parent), state_(std::move(state)) {
    setMinimumSize(400, 260);
    setMouseTracking(true);
}

void RasterCanvas::set_options(double seconds, int per_page, int page, bool by_unit) {
    seconds_ = seconds;
    per_page_ = per_page;
    page_ = page;
    by_unit_ = by_unit;
}

int RasterCanvas::pages() const {
    const int n = state_->num_channels();
    return per_page_ <= 0 ? 1 : std::max(1, (n + per_page_ - 1) / per_page_);
}

void RasterCanvas::range(int& first, int& count) const {
    const int n = static_cast<int>(names_.size());
    first = per_page_ <= 0 ? 0 : std::min(page_, pages() - 1) * per_page_;
    count = per_page_ <= 0 ? n : std::min(per_page_, n - first);
}

int RasterCanvas::channel_at(double y) const {
    int first, count;
    range(first, count);
    const double h = height() - kTop - kBottom;
    if (count <= 0 || y < kTop || y >= kTop + h) return -1;
    return first + std::min(count - 1, static_cast<int>((y - kTop) / h * count));
}

void RasterCanvas::refresh() {
    names_ = state_->channel_names();
    bad_ = state_->bad_channels();
    int first, count;
    range(first, count);
    const int w = std::max(1, width() - kLeft - kRight), h = std::max(1, height() - kTop - kBottom);
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(QColor(theme::BG_PLOT));
    const double row = count > 0 ? double(h) / count : h;
    if (count > 0) {
        QPainter p(&img);
        for (int i = 0; i < count; ++i)
            if (first + i < static_cast<int>(bad_.size()) && bad_[first + i])
                p.fillRect(QRectF(0, i * row, w, std::max(1.0, row)), QColor("#262626"));
        if (row >= 6) {
            p.setPen(QColor("#1E1E1E"));
            for (int i = 1; i < count; ++i) p.drawLine(QPointF(0, i * row), QPointF(w, i * row));
        }
    }
    int64_t t_end = 0, t_from = 0;
    const auto events = state_->raster(seconds_, t_end, t_from);
    kept_ = (t_end - t_from) / state_->sample_rate();
    const double span = seconds_ * state_->sample_rate();
    const int mark = std::max(1, static_cast<int>(row * 0.8));
    QRgb colors[9];
    for (int i = 0; i < 9; ++i) colors[i] = theme::unit_color(i).rgb();
    const QRgb plain = QColor("#E5E5E5").rgb();
    for (const auto& e : events) {
        const int i = e.ch - first;
        if (i < 0 || i >= count) continue;
        const int x = static_cast<int>((1.0 - (t_end - e.t) / span) * (w - 1));
        if (x < 0 || x >= w) continue;
        const QRgb c = !by_unit_ ? plain : e.uid <= 0 ? colors[0] : colors[1 + (e.uid - 1) % 8];
        const int y0 = static_cast<int>(i * row + (row - mark) / 2);
        for (int y = std::max(0, y0); y < std::min(h, y0 + mark); ++y)
            reinterpret_cast<QRgb*>(img.scanLine(y))[x] = c;
    }
    image_ = std::move(img);
    update();
}

void RasterCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    if (image_.isNull()) return;
    const QRectF area(kLeft, kTop, width() - kLeft - kRight, height() - kTop - kBottom);
    p.drawImage(area, image_);
    p.setPen(QColor(theme::PLOT_FG));
    if (kept_ < seconds_ - 0.2) {  // 空白是「没有数据」还是「没有放电」要分清
        const double x = area.left() + area.width() * (1.0 - std::max(0.0, kept_) / seconds_);
        p.fillRect(QRectF(area.left(), area.top(), x - area.left(), area.height()), QColor("#1C1C1C"));
        p.drawText(QRectF(area.left() + 6, area.top() + 4, 260, 16), QStringLiteral("灰色区域：这段时间没有数据"));
    }
    p.drawLine(area.topLeft(), area.bottomLeft());
    p.drawLine(area.bottomLeft(), area.bottomRight());
    p.setFont(QFont("Microsoft YaHei", 8));
    int first, count;
    range(first, count);
    if (count > 0) {
        const double row = area.height() / count;
        const int step = std::max(1, static_cast<int>(std::ceil(13.0 / row)));
        for (int i = 0; i < count; i += step)
            p.drawText(QRectF(0, area.top() + i * row, kLeft - 5, std::max(row, 12.0)),
                       Qt::AlignRight | Qt::AlignTop, QString::fromStdString(names_[first + i]));
    }
    for (int k = 0; k <= 5; ++k) {
        const double x = area.left() + area.width() * k / 5.0;
        p.drawLine(QPointF(x, area.bottom()), QPointF(x, area.bottom() + 4));
        const QString text = k == 5 ? QStringLiteral("现在") : QStringLiteral("−%1 s").arg(seconds_ * (5 - k) / 5.0, 0, 'g', 3);
        p.drawText(QRectF(x - 30, area.bottom() + 5, k == 5 ? 34 : 60, 14),
                   k == 5 ? Qt::AlignRight : Qt::AlignHCenter, text);
    }
}

void RasterCanvas::mouseMoveEvent(QMouseEvent* e) {
    const int ch = channel_at(e->position().y());
    if (ch < 0 || ch >= static_cast<int>(names_.size())) { setToolTip(QString()); return; }
    setToolTip(QStringLiteral("%1 · %2 Hz%3\n双击看单通道")
                   .arg(QString::fromStdString(names_[ch])).arg(state_->channel_rate(ch), 0, 'f', 1)
                   .arg(bad_[ch] ? QStringLiteral(" · 坏道") : QString()));
}

void RasterCanvas::mouseDoubleClickEvent(QMouseEvent* e) {
    const int ch = channel_at(e->position().y());
    if (ch >= 0) emit channelActivated(ch);
}

RasterPanel::RasterPanel(std::shared_ptr<StateStore> state, QWidget* parent)
    : QWidget(parent), state_(std::move(state)) {
    setAttribute(Qt::WA_StyledBackground);  // 自定义控件要这个属性才会画样式表里的底色
    setStyleSheet(QString(
        "QWidget { background-color: %1; color: %2; }"
        "QComboBox { background-color: #F5F5F5; color: #000000; border: 1px solid #ADADAD; padding: 2px 8px; }"
        "QComboBox QAbstractItemView { background-color: #F5F5F5; color: #000000; }"
        "QToolTip { color: #000000; background-color: #F5F5F5; border: 1px solid #ADADAD; }")
        .arg(theme::BG_PLOT, theme::PLOT_FG));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(4);
    auto* bar = new QHBoxLayout();
    bar->setSpacing(8);
    time_combo_ = new QComboBox(this);
    for (int s : {2, 5, 10, 30, 60}) time_combo_->addItem(QStringLiteral("最近 %1 秒").arg(s), s);
    time_combo_->setCurrentIndex(2);
    size_combo_ = new QComboBox(this);
    size_combo_->addItem(QStringLiteral("全部通道"), 0);
    for (int n : {32, 64, 128, 256}) size_combo_->addItem(QStringLiteral("每页 %1 道").arg(n), n);
    for (auto* c : {time_combo_, size_combo_}) theme::apply_native_combo_style(c);
    unit_check_ = new QCheckBox(QStringLiteral("按单元上色"), this);
    unit_check_->setStyleSheet(QString("background:%1;color:%2;").arg(theme::BG_PLOT, theme::PLOT_FG));
    unit_check_->setChecked(true);
    page_label_ = new QLabel(this);
    auto* prev = new QPushButton(QStringLiteral("◀ 上一页"), this);
    auto* next = new QPushButton(QStringLiteral("下一页 ▶"), this);
    for (auto* b : {prev, next})
        b->setStyleSheet(QString("color:%1; background:#1e1e1e; border:1px solid #444; padding:3px 10px;").arg(theme::PLOT_FG));
    bar->addWidget(time_combo_);
    bar->addWidget(size_combo_);
    bar->addWidget(unit_check_);
    bar->addStretch(1);
    bar->addWidget(page_label_);
    bar->addWidget(prev);
    bar->addWidget(next);
    root->addLayout(bar);
    canvas_ = new RasterCanvas(state_, this);
    root->addWidget(canvas_, 1);
    connect(canvas_, &RasterCanvas::channelActivated, this, &RasterPanel::channelActivated);
    connect(time_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { apply(); });
    connect(size_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { page_ = 0; apply(); });
    connect(unit_check_, &QCheckBox::toggled, this, [this] { apply(); });
    connect(prev, &QPushButton::clicked, this, [this] { page_ = std::max(0, page_ - 1); apply(); });
    connect(next, &QPushButton::clicked, this, [this] { page_ = std::min(canvas_->pages() - 1, page_ + 1); apply(); });
    apply();
}

void RasterPanel::apply() {
    canvas_->set_options(time_combo_->currentData().toDouble(), size_combo_->currentData().toInt(), page_,
                         unit_check_->isChecked());
    page_ = std::clamp(page_, 0, canvas_->pages() - 1);
    page_label_->setText(QStringLiteral("第 %1 / %2 页").arg(page_ + 1).arg(canvas_->pages()));
    canvas_->refresh();
}

void RasterPanel::refresh() {
    const int pause = time_combo_->currentData().toInt() > 10 ? 500 : 150;  // 时间窗长时事件多，放慢刷新
    if (timer_.isValid() && timer_.elapsed() < pause) return;
    timer_.restart();
    apply();
}

}  // namespace app
