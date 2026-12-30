#include "raster_panel.h"
#include "hud.h"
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
constexpr int kLeft = 58, kRight = 12, kTop = 6, kBottom = 26;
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
                p.fillRect(QRectF(0, i * row, w, std::max(1.0, row)), QColor("#262c34"));
        if (row >= 6) {
            p.setPen(QColor("#0e1e2e"));
            for (int i = 1; i < count; ++i) p.drawLine(QPointF(0, i * row), QPointF(w, i * row));
        }
    }
    rate_max_ = 0.0f;
    if (seconds_ > 60) {  // 逐个事件只留 60 秒，更长的看发放率
        image_ = std::move(img);
        draw_rates(first, count);
        update();
        return;
    }
    int64_t t_end = 0, t_from = 0;
    const auto events = state_->raster(seconds_, t_end, t_from);
    kept_ = (t_end - t_from) / state_->sample_rate();
    const double span = seconds_ * state_->sample_rate();
    const int mark = std::max(1, static_cast<int>(row * 0.8));
    QRgb colors[9];
    for (int i = 0; i < 9; ++i) colors[i] = theme::unit_color(i).rgb();
    const QRgb plain = qRgb(205, 232, 245);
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

void RasterCanvas::draw_rates(int first, int count) {
    const int cols = static_cast<int>(seconds_ / StateStore::kHistBinS);
    const auto r = state_->rate_history(cols);
    std::vector<float> good;
    int oldest = cols;
    for (int i = 0; i < count; ++i)
        for (int c = 0; c < cols; ++c) {
            const float v = r[static_cast<size_t>(first + i) * cols + c];
            if (v < 0) continue;
            oldest = std::min(oldest, c);
            if (!bad_[first + i]) good.push_back(v);
        }
    kept_ = (cols - oldest) * StateStore::kHistBinS;
    rate_max_ = 10.0f;
    if (!good.empty()) {  // 上限取 99.5% 分位，个别爆发不把其余压暗
        const size_t k = static_cast<size_t>(0.995 * (good.size() - 1));
        std::nth_element(good.begin(), good.begin() + k, good.end());
        rate_max_ = std::max(rate_max_, good[k]);
    }
    const int w = image_.width(), h = image_.height();
    if (count <= 0) return;
    std::vector<float> line(cols);
    for (int y = 0; y < h; ++y) {
        const int r0 = static_cast<int>(static_cast<int64_t>(y) * count / h), r1 = std::max(r0 + 1, static_cast<int>(static_cast<int64_t>(y + 1) * count / h));
        std::fill(line.begin(), line.end(), -1.0f);
        for (int i = r0; i < std::min(r1, count); ++i)
            if (!bad_[first + i])
                for (int c = 0; c < cols; ++c) line[c] = std::max(line[c], r[static_cast<size_t>(first + i) * cols + c]);
        auto* px = reinterpret_cast<QRgb*>(image_.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const float v = line[static_cast<size_t>(static_cast<int64_t>(x) * cols / w)];
            if (v >= 0) px[x] = theme::heat_color(v / rate_max_).rgb();
        }
    }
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
        const QRectF none(area.left(), area.top(), x - area.left(), area.height());
        p.fillRect(none, QColor("#0d1926"));
        p.fillRect(none, QBrush(QColor(120, 150, 175, 40), Qt::BDiagPattern));
        if (none.width() > 130) p.drawText(none.adjusted(8, 6, 0, 0), Qt::AlignLeft | Qt::AlignTop, QStringLiteral("斜纹：还没有数据"));
    }
    p.drawLine(area.topLeft(), area.bottomLeft());
    p.drawLine(area.bottomLeft(), area.bottomRight());
    p.setFont(theme::num_font(10, false));
    int first, count;
    range(first, count);
    if (count > 0) {
        const double row = area.height() / count;
        if (selected_ >= first && selected_ < first + count) {
            const QRectF r(area.left(), area.top() + (selected_ - first) * row, area.width(), std::max(2.0, row));
            p.fillRect(r, QColor(101, 244, 218, 34));
            p.setPen(QPen(QColor(theme::ACCENT_PRIMARY), 1));
            p.drawLine(r.topLeft(), r.topRight());
            p.drawLine(r.bottomLeft(), r.bottomRight());
        }
        hud::channel_axis(p, area, names_, first, count);
        p.setPen(QColor(theme::PLOT_FG));
    }
    if (rate_max_ > 0) {
        const QRectF bar(area.right() - 190, area.top() + 8, 110, 9);
        p.fillRect(bar.adjusted(-30, -5, 76, 7), QColor(8, 20, 33, 215));
        for (int i = 0; i < 110; ++i) p.fillRect(QRectF(bar.left() + i, bar.top(), 1.3, bar.height()), theme::heat_color(i / 109.0f));
        p.drawText(QRectF(bar.left() - 26, bar.top() - 3, 22, 14), Qt::AlignRight | Qt::AlignVCenter, "0");
        p.drawText(QRectF(bar.right() + 5, bar.top() - 3, 70, 14), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("≥ %1 Hz").arg(rate_max_, 0, 'f', 0));
    }
    for (int k = 0; k <= 5; ++k) {
        const double x = area.left() + area.width() * k / 5.0;
        p.drawLine(QPointF(x, area.bottom()), QPointF(x, area.bottom() + 4));
        const QString text = k == 5 ? QStringLiteral("现在") : QStringLiteral("−%1 s").arg(seconds_ * (5 - k) / 5.0, 0, 'g', 3);
        p.drawText(QRectF(x - 30, area.bottom() + 5, k == 5 ? 34 : 60, 14),
                   k == 5 ? Qt::AlignRight : Qt::AlignHCenter, text);
    }
}

void RasterCanvas::mousePressEvent(QMouseEvent* e) {
    const int ch = channel_at(e->position().y());
    if (e->button() == Qt::LeftButton && ch >= 0) emit channelSelected(ch);
}

void RasterCanvas::mouseMoveEvent(QMouseEvent* e) {
    const int ch = channel_at(e->position().y());
    if (ch < 0 || ch >= static_cast<int>(names_.size())) { setToolTip(QString()); return; }
    setToolTip(QStringLiteral("%1 · %2 Hz%3\n单击选中，双击看单通道")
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
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(6);
    auto* bar = new QHBoxLayout();
    bar->setSpacing(8);
    time_combo_ = new QComboBox(this);
    for (int s : {2, 5, 10, 30, 60}) time_combo_->addItem(QStringLiteral("最近 %1 秒").arg(s), s);
    time_combo_->addItem(QStringLiteral("最近 5 分钟（发放率）"), 300);
    time_combo_->setCurrentIndex(2);
    size_combo_ = new QComboBox(this);
    size_combo_->addItem(QStringLiteral("全部通道"), 0);
    for (int n : {32, 64, 128, 256}) size_combo_->addItem(QStringLiteral("每页 %1 道").arg(n), n);
    unit_check_ = new QCheckBox(QStringLiteral("按单元上色"), this);
    unit_check_->setChecked(true);
    page_label_ = new QLabel(this);
    auto* prev = new QPushButton(QStringLiteral("◀ 上一页"), this);
    auto* next = new QPushButton(QStringLiteral("下一页 ▶"), this);
    bar->addWidget(time_combo_);
    bar->addWidget(size_combo_);
    bar->addWidget(unit_check_);
    legend_ = new QLabel(this);
    legend_->setStyleSheet(QString("color:%1; font-size:11px;").arg(theme::PLOT_MUTED));
    bar->addWidget(legend_);
    bar->addStretch(1);
    bar->addWidget(page_label_);
    bar->addWidget(prev);
    bar->addWidget(next);
    root->addLayout(bar);
    canvas_ = new RasterCanvas(state_, this);
    root->addWidget(canvas_, 1);
    connect(canvas_, &RasterCanvas::channelSelected, this, &RasterPanel::channelSelected);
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
    const int pages = canvas_->pages();
    page_label_->setText(pages > 1 ? QStringLiteral("第 %1 / %2 页").arg(page_ + 1).arg(pages) : QString());
    for (auto* b : findChildren<QPushButton*>()) b->setVisible(pages > 1);  // 只有一页时不占地方
    const bool rates = time_combo_->currentData().toInt() > 60;
    unit_check_->setVisible(!rates);  // 看发放率时颜色表示快慢，和单元无关
    legend_->setText(rates ? QStringLiteral("颜色 = 每半秒的发放率；斜纹或空白 = 没有数据")
                     : unit_check_->isChecked() ? QStringLiteral("每条短线一次放电；彩色 = 归到这一道的第几个单元，灰 = 未归类；灰底 = 坏道")
                                                : QStringLiteral("每条短线一次放电；灰底 = 坏道"));
    canvas_->refresh();
}

void RasterPanel::refresh() {
    const int pause = time_combo_->currentData().toInt() > 10 ? 500 : 150;  // 时间窗长时事件多，放慢刷新
    if (timer_.isValid() && timer_.elapsed() < pause) return;
    timer_.restart();
    apply();
}

}  // namespace app
