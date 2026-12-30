#include "map_panel.h"
#include "settings.h"
#include "theme.h"

#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <map>

namespace app {

MapCanvas::MapCanvas(std::shared_ptr<StateStore> state, QWidget* parent)
    : QWidget(parent), state_(std::move(state)) {
    setMinimumSize(400, 180);
    setMouseTracking(true);
}

void MapCanvas::refresh(const ChannelMap& map, int metric, const std::vector<float>& impedance) {
    const auto names = state_->channel_names();
    const LiveFrame live = state_->live();
    const int n = std::min(static_cast<int>(names.size()), static_cast<int>(live.ch.size()));
    static const char* suffix[] = {" Hz", " 个", " µV", "", " kΩ"};
    metric_ = metric;
    unit_ = QString::fromUtf8(suffix[metric]);
    real_ = !map.empty();
    sites_.clear();
    wires_.clear();
    const PortLayout grid = real_ ? PortLayout{} : port_layout(names);
    boards_ = grid.boards;
    std::vector<float> good;
    for (int ch = 0; ch < n; ++ch) {
        Site s{ch, 0.0, 0.0, QString::fromStdString(names[ch]), 0.0f, live.ch[ch].bad, false, {}};
        if (real_) {
            const ChannelPos* p = map.find(names[ch]);
            if (!p) continue;  // 表里没有的通道不画，数量在上方说明
            s.x = p->x;
            s.y = p->y;
        } else {
            s.x = grid.pos[ch].x;
            s.y = grid.pos[ch].y;
        }
        const auto& c = live.ch[ch];
        s.known = c.measured;
        switch (metric) {
        case Rate: s.value = c.rate; break;
        case Units: s.value = static_cast<float>(c.units); break;
        case Noise: s.value = c.sigma; break;
        case Snr: for (const auto& u : state_->unit_summaries(ch)) if (u.uid > 0) s.value = std::max(s.value, u.snr); break;
        default:
            s.known = ch < static_cast<int>(impedance.size()) && impedance[ch] >= 0;
            s.value = s.known ? impedance[ch] : 0.0f;
        }
        if (!s.bad && s.known) good.push_back(s.value);
        sites_.push_back(s);
    }
    deep_ = map.deep();
    if (deep_) {  // 立体构型在平面上画成「每列一根丝、纵向为深度」，不然同一根丝上的触点会叠成一个点
        std::map<std::string, std::vector<int>> wires;
        double lo = 1e18, hi = -1e18;
        for (size_t i = 0; i < sites_.size(); ++i) {
            const ChannelPos* q = map.find(names[sites_[i].ch]);
            wires[q->shank.empty() ? std::to_string(q->x) + "," + std::to_string(q->y) : q->shank].push_back(static_cast<int>(i));
            sites_[i].y = q->z;
            lo = std::min(lo, q->z); hi = std::max(hi, q->z);
        }
        const double gap = std::max(1.0, (hi - lo) * 1.6 / std::max<size_t>(2, wires.size()));
        int k = 0;
        for (const auto& w : wires) {
            std::map<double, int> same;  // 同一深度上不止一个触点时并排放
            for (int i : w.second) sites_[i].x = k * gap + 0.28 * gap * same[sites_[i].y]++;
            wires_.push_back({map.find(names[sites_[w.second.front()].ch])->shank, k * gap});
            ++k;
        }
    }
    // 上限取好道的 98% 分位并取整：不会全部顶到最亮，也不会被一两个极端值压暗。
    static const float floor_max[] = {10, 4, 8, 8, 100};
    float top = floor_max[metric];
    mid_ = 0.0f;
    if (!good.empty()) {
        std::sort(good.begin(), good.end());
        mid_ = good[good.size() / 2];
        top = std::max(top, 1.12f * good[static_cast<size_t>(0.98 * (good.size() - 1))]);
    }
    const float mag = std::pow(10.0f, std::floor(std::log10(top))), q = top / mag;
    max_ = 10 * mag;
    for (float s : {8.f, 6.f, 5.f, 4.f, 3.f, 2.5f, 2.f, 1.5f, 1.f}) if (q <= s + 1e-4f) max_ = s * mag;  // 贴着数据取整，不一下跳到两倍
    update();
}

int MapCanvas::site_at(const QPointF& pos) const {
    for (int i = static_cast<int>(sites_.size()) - 1; i >= 0; --i) {
        const QPointF d = sites_[i].at - pos;
        if (d.x() * d.x() + d.y() * d.y() <= radius_ * radius_ * 1.3) return i;
    }
    return -1;
}

void MapCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    if (sites_.empty()) {
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("构型表里没有当前这些通道，请核对端口字母和编号"));
        return;
    }
    double x0 = 1e18, x1 = -1e18, y0 = 1e18, y1 = -1e18;
    for (const auto& s : sites_) {
        x0 = std::min(x0, s.x); x1 = std::max(x1, s.x);
        y0 = std::min(y0, s.y); y1 = std::max(y1, s.y);
    }
    for (const auto& b : boards_) {
        x0 = std::min(x0, b.x); x1 = std::max(x1, b.x + b.w);
        y0 = std::min(y0, b.y); y1 = std::max(y1, b.y + b.h);
    }
    const double left = deep_ ? 76 : 24, top = deep_ ? 30 : 16;  // 立体构型左边写深度，上边写丝号
    const QRectF area(left, top, width() - 106 - left, height() - 28 - top);
    const double sx = std::max(1e-9, x1 - x0), sy = std::max(1e-9, y1 - y0);
    const double k = std::min((area.width() - 40) / std::max(sx, 1e-3), (area.height() - 40) / std::max(sy, 1e-3));
    double nearest = 1e18;  // 圆点半径按最近邻间距定，不互相盖住
    for (size_t i = 0; i < sites_.size(); ++i)
        for (size_t j = i + 1; j < sites_.size(); ++j) {
            const double d = std::hypot(sites_[i].x - sites_[j].x, sites_[i].y - sites_[j].y);
            if (d > 0) nearest = std::min(nearest, d);
        }
    radius_ = std::clamp(nearest * k * 0.44, 3.0, 26.0);
    p.setRenderHint(QPainter::Antialiasing, true);
    QFont f("Microsoft YaHei");
    f.setPixelSize(std::clamp(static_cast<int>(radius_ * 0.62), 8, 12));
    p.setFont(f);
    for (const auto& b : boards_) {
        const QRectF r(area.center().x() + (b.x - (x0 + x1) / 2) * k, area.center().y() + (b.y - (y0 + y1) / 2) * k, b.w * k, b.h * k);
        p.setPen(QPen(QColor(110, 190, 205, 110), 1));
        p.setBrush(QColor(40, 110, 135, 26));
        p.drawRoundedRect(r, 4, 4);
        p.setPen(QColor("#a9d6e2"));
        p.setFont(theme::num_font(14));
        p.drawText(QRectF(r.left(), r.top() - 19, r.width(), 17), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("端口 ") + QString::fromStdString(b.name));
    }
    if (deep_) {
        p.setFont(theme::num_font(12));
        double last = -1e9;
        for (const auto& w : wires_) {
            const double x = area.center().x() + (w.second - (x0 + x1) / 2) * k;
            if (w.first.empty() || x - last < 34) continue;
            last = x;
            p.setPen(QColor("#a9d6e2"));
            p.drawText(QRectF(x - 40, 6, 80, 16), Qt::AlignCenter, QStringLiteral("丝 ") + QString::fromStdString(w.first));
        }
        double shown = -1e9;
        std::vector<double> depths;
        for (const auto& s : sites_) depths.push_back(s.y);
        std::sort(depths.begin(), depths.end());
        for (double d : depths) {
            const double y = area.center().y() + (d - (y0 + y1) / 2) * k;
            if (y - shown < 18) continue;
            shown = y;
            p.setPen(QPen(QColor(110, 190, 205, 46), 1));
            p.drawLine(QPointF(area.left() - 4, y), QPointF(area.right(), y));
            p.setPen(QColor("#a9d6e2"));
            p.drawText(QRectF(4, y - 8, area.left() - 12, 16), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("%1 µm").arg(d, 0, 'f', 0));
        }
    }
    p.setFont(f);
    for (auto& s : sites_) {
        s.at = QPointF(area.center().x() + (s.x - (x0 + x1) / 2) * k, area.center().y() + (s.y - (y0 + y1) / 2) * k);
        const QColor c = s.bad ? QColor("#39444f") : !s.known ? QColor("#0d1926") : theme::heat_color(s.value / max_);
        p.setPen(QPen(s.ch == selected_ ? QColor(theme::ACCENT_PRIMARY) : QColor("#6d8296"), s.ch == selected_ ? 3 : 1));
        p.setBrush(c);
        p.drawEllipse(s.at, radius_, radius_);
        if (s.bad) p.drawLine(s.at - QPointF(radius_, radius_) * 0.7, s.at + QPointF(radius_, radius_) * 0.7);
        if (radius_ >= 13) {
            p.setPen(theme::ink_on(c));
            p.drawText(QRectF(s.at.x() - radius_, s.at.y() - radius_, 2 * radius_, 2 * radius_), Qt::AlignCenter, s.name);
        }
    }
    for (const auto& s : sites_) {  // 圆点太小写不下名字时，单独标出选中的那一道
        if (s.ch != selected_ || radius_ >= 13) continue;
        p.setPen(QPen(QColor(theme::ACCENT_PRIMARY), 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(s.at, radius_ + 5, radius_ + 5);
        p.setFont(theme::num_font(13));
        const QString t = s.name + QStringLiteral(" · ") + (s.known ? QString::number(s.value, 'f', 1) + unit_ : QStringLiteral("没测过"));
        const double tw = p.fontMetrics().horizontalAdvance(t) + 14;
        QRectF box(s.at.x() + radius_ + 9, s.at.y() - 32, tw, 22);
        if (box.right() > area.right()) box.moveRight(s.at.x() - radius_ - 9);
        if (box.top() < 2) box.moveTop(s.at.y() + 10);
        p.setBrush(QColor(8, 20, 33, 230));
        p.drawRoundedRect(box, 3, 3);
        p.setPen(QColor("#f4fbff"));
        p.drawText(box, Qt::AlignCenter, t);
    }
    const QRectF bar(width() - 70, 30, 14, std::max(60, height() - 90));
    for (int i = 0; i < static_cast<int>(bar.height()); ++i)
        p.fillRect(QRectF(bar.left(), bar.bottom() - i - 1, bar.width(), 1.5), theme::heat_color(i / float(bar.height())));
    f.setPixelSize(11);
    p.setFont(f);
    p.setPen(QColor(theme::PLOT_FG));
    p.drawText(QPointF(bar.right() + 4, bar.top() + 6), QString::number(max_, 'f', 0) + unit_);
    p.drawText(QPointF(bar.right() + 4, bar.bottom()), "0");
    if (mid_ > 0) {  // 中位数游标
        const double y = bar.bottom() - bar.height() * std::min(1.0f, mid_ / max_);
        p.drawLine(QPointF(bar.left() - 6, y), QPointF(bar.right(), y));
        p.drawText(QRectF(bar.left() - 96, y - 8, 86, 16), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("中位 %1").arg(mid_, 0, 'f', 1));
    }
    if (deep_) p.drawText(QPointF(24, height() - 10), QStringLiteral("每列一根丝，从上到下由浅到深（%1–%2 µm）").arg(y0, 0, 'f', 0).arg(y1, 0, 'f', 0));
    if (real_ && !deep_) {
        const double um = std::pow(10.0, std::floor(std::log10(std::max(1.0, sx / 3))));
        p.drawLine(QPointF(24, height() - 14), QPointF(24 + um * k, height() - 14));
        p.drawText(QPointF(30 + um * k, height() - 10), QStringLiteral("%1 µm").arg(um));
    }
}

void MapCanvas::mouseMoveEvent(QMouseEvent* e) {
    const int i = site_at(e->position());
    setToolTip(i < 0 ? QString()
                     : QStringLiteral("%1 · %2%3%4%5\n单击选中，双击看单通道").arg(sites_[i].name, sites_[i].known ? QString::number(sites_[i].value, 'f', 1) : QStringLiteral("没测过")).arg(sites_[i].known ? unit_ : QString(),
                           real_ ? QStringLiteral(" · (%1, %2) µm").arg(sites_[i].x).arg(sites_[i].y) : QString(),
                           sites_[i].bad ? QStringLiteral(" · 坏道") : QString()));
}

void MapCanvas::mousePressEvent(QMouseEvent* e) {
    const int i = site_at(e->position());
    if (e->button() == Qt::LeftButton && i >= 0) emit channelSelected(sites_[i].ch);
}

void MapCanvas::mouseDoubleClickEvent(QMouseEvent* e) {
    const int i = site_at(e->position());
    if (i >= 0) emit channelActivated(sites_[i].ch);
}

MapPanel::MapPanel(std::shared_ptr<StateStore> state, QWidget* parent)
    : QWidget(parent), state_(std::move(state)) {
    setAttribute(Qt::WA_StyledBackground);  // 自定义控件要这个属性才会画样式表里的底色
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(6);
    auto* bar = new QHBoxLayout();
    bar->setSpacing(8);
    metric_ = new QComboBox(this);
    metric_->addItems({QStringLiteral("颜色：最近 2 秒发放率"), QStringLiteral("颜色：单元数"),
                       QStringLiteral("颜色：噪声 σ"), QStringLiteral("颜色：最好单元的信噪比"),
                       QStringLiteral("颜色：阻抗（RHX 里测过才有）")});
    auto* import = new QPushButton(QStringLiteral("导入构型表…"), this);
    clear_btn_ = new QPushButton(QStringLiteral("移除构型表"), this);
    note_ = new QLabel(this);
    note_->setStyleSheet(QString("color:%1;").arg(theme::PLOT_MUTED));
    bar->addWidget(metric_);
    bar->addWidget(import);
    bar->addWidget(clear_btn_);
    bar->addWidget(note_, 1);
    root->addLayout(bar);
    canvas_ = new MapCanvas(state_, this);
    root->addWidget(canvas_, 1);
    connect(canvas_, &MapCanvas::channelSelected, this, &MapPanel::channelSelected);
    connect(canvas_, &MapCanvas::channelActivated, this, &MapPanel::channelActivated);
    connect(import, &QPushButton::clicked, this, &MapPanel::import_csv);
    connect(clear_btn_, &QPushButton::clicked, this, [this] {
        map_.clear();
        file_.clear();
        settings().remove("channel_map");
        update_note();
        emit mapChanged();
    });
    const QString saved = settings().value("channel_map").toString();
    if (!saved.isEmpty()) load(saved, true);
    update_note();
}

void MapPanel::import_csv() {
    // 不用 exec()：采集循环跑在界面线程，阻塞式对话框会让 RHX 缓冲区满而停录。
    if (dialog_) { dialog_->raise(); return; }
    auto* dialog = new QFileDialog(this, QStringLiteral("选择电极构型表"), QFileInfo(file_).absolutePath(), "CSV (*.csv)");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    connect(dialog, &QFileDialog::fileSelected, this, [this](const QString& path) { load(path, false); });
    dialog->setWindowModality(Qt::NonModal);
    dialog_ = dialog;
    dialog->show();
}

void MapPanel::load(const QString& path, bool quiet) {
    QFile f(path);
    std::string err = "文件打不开";
    if (f.open(QIODevice::ReadOnly) && map_.parse(f.readAll().toStdString(), err)) {
        file_ = path;
        settings().setValue("channel_map", path);
        emit mapChanged();
    } else if (!quiet) {
        auto* box = new QMessageBox(QMessageBox::Warning, QStringLiteral("构型表没有导入"),
                                    QString::fromStdString(err), QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setWindowModality(Qt::NonModal);
        box->show();
    }
    update_note();
}

void MapPanel::update_note() {
    clear_btn_->setEnabled(!map_.empty());
    if (map_.empty()) {
        note_->setText(QStringLiteral("没有构型表：按端口和编号排列，位置不代表真实电极"));
        return;
    }
    int hit = 0;
    const auto names = state_->channel_names();
    for (const auto& n : names) hit += map_.find(n) != nullptr;
    note_->setText(QStringLiteral("%1：表内 %2 道，当前 %3 道里对上 %4 道")
                       .arg(QFileInfo(file_).fileName()).arg(map_.size()).arg(names.size()).arg(hit));
}

void MapPanel::refresh() {
    if (timer_.isValid() && timer_.elapsed() < 200) return;
    timer_.restart();
    if (auto names = state_->channel_names(); names != last_names_) { last_names_ = std::move(names); update_note(); }
    canvas_->refresh(map_, metric_->currentIndex(), impedance_);
}

}  // namespace app
