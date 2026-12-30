#include "map_panel.h"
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
#include <QSettings>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace app {

MapCanvas::MapCanvas(std::shared_ptr<StateStore> state, QWidget* parent)
    : QWidget(parent), state_(std::move(state)) {
    setMinimumSize(400, 260);
    setMouseTracking(true);
}

void MapCanvas::refresh(const ChannelMap& map, int metric) {
    const auto names = state_->channel_names();
    const auto rates = state_->all_rates();
    const auto units = state_->all_unit_counts();
    const auto bad = state_->bad_channels();
    const int n = static_cast<int>(names.size());
    static const char* suffix[] = {" Hz", " 个", " µV", ""};
    unit_ = QString::fromUtf8(suffix[metric]);
    real_ = !map.empty();
    sites_.clear();
    max_ = metric == 0 ? 10.0f : metric == 1 ? 4.0f : metric == 2 ? 5.0f : 5.0f;
    for (int ch = 0; ch < n; ++ch) {
        Site s{ch, double(ch % 32), double(ch / 32), QString::fromStdString(names[ch]), 0.0f, bad[ch] != 0, {}};
        if (real_) {
            const ChannelPos* p = map.find(names[ch]);
            if (!p) continue;  // 表里没有的通道不画，数量在上方说明
            s.x = p->x;
            s.y = p->y;
        }
        const ChannelNoise q = metric >= 2 ? state_->channel_noise(ch) : ChannelNoise{};
        s.value = metric == 0 ? rates[ch] : metric == 1 ? units[ch] : metric == 2 ? q.sigma
                  : q.sigma > 1e-6f ? q.amp99 / q.sigma : 0.0f;
        if (!s.bad) max_ = std::max(max_, s.value);
        sites_.push_back(s);
    }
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
    const QRectF area(24, 16, width() - 130, height() - 44);
    const double sx = std::max(1e-9, x1 - x0), sy = std::max(1e-9, y1 - y0);
    const double k = std::min((area.width() - 40) / std::max(sx, 1e-3), (area.height() - 40) / std::max(sy, 1e-3));
    double nearest = 1e18;  // 圆点半径按最近邻间距定，不互相盖住
    for (size_t i = 0; i < sites_.size(); ++i)
        for (size_t j = i + 1; j < std::min(sites_.size(), i + 40); ++j) {
            const double d = std::hypot(sites_[i].x - sites_[j].x, sites_[i].y - sites_[j].y);
            if (d > 0) nearest = std::min(nearest, d);
        }
    radius_ = std::clamp(nearest * k * 0.44, 3.0, 26.0);
    p.setRenderHint(QPainter::Antialiasing, true);
    QFont f("Microsoft YaHei");
    f.setPixelSize(std::clamp(static_cast<int>(radius_ * 0.62), 8, 12));
    p.setFont(f);
    for (auto& s : sites_) {
        s.at = QPointF(area.center().x() + (s.x - (x0 + x1) / 2) * k, area.center().y() + (s.y - (y0 + y1) / 2) * k);
        const QColor c = s.bad ? QColor("#5A5A5A") : theme::heat_color(s.value / max_);
        p.setPen(QPen(QColor("#9A9A9A"), 1));
        p.setBrush(c);
        p.drawEllipse(s.at, radius_, radius_);
        if (s.bad) p.drawLine(s.at - QPointF(radius_, radius_) * 0.7, s.at + QPointF(radius_, radius_) * 0.7);
        if (radius_ >= 15) {
            p.setPen(c.lightness() > 130 ? QColor("#1A1A1A") : QColor("#FFFFFF"));
            p.drawText(QRectF(s.at.x() - radius_, s.at.y() - radius_, 2 * radius_, 2 * radius_), Qt::AlignCenter, s.name);
        }
    }
    const QRectF bar(width() - 70, 30, 14, std::max(60, height() - 90));
    for (int i = 0; i < static_cast<int>(bar.height()); ++i)
        p.fillRect(QRectF(bar.left(), bar.bottom() - i - 1, bar.width(), 1.5), theme::heat_color(i / float(bar.height())));
    f.setPixelSize(11);
    p.setFont(f);
    p.setPen(QColor(theme::PLOT_FG));
    p.drawText(QPointF(bar.right() + 4, bar.top() + 6), QString::number(max_, 'f', 0) + unit_);
    p.drawText(QPointF(bar.right() + 4, bar.bottom()), "0");
    if (real_) {
        const double um = std::pow(10.0, std::floor(std::log10(std::max(1.0, sx / 3))));
        p.drawLine(QPointF(24, height() - 14), QPointF(24 + um * k, height() - 14));
        p.drawText(QPointF(30 + um * k, height() - 10), QStringLiteral("%1 µm").arg(um));
    }
}

void MapCanvas::mouseMoveEvent(QMouseEvent* e) {
    const int i = site_at(e->position());
    setToolTip(i < 0 ? QString()
                     : QStringLiteral("%1 · %2%3%4%5").arg(sites_[i].name).arg(sites_[i].value, 0, 'f', 1).arg(unit_,
                           real_ ? QStringLiteral(" · (%1, %2) µm").arg(sites_[i].x).arg(sites_[i].y) : QString(),
                           sites_[i].bad ? QStringLiteral(" · 坏道") : QString()));
}

void MapCanvas::mouseDoubleClickEvent(QMouseEvent* e) {
    const int i = site_at(e->position());
    if (i >= 0) emit channelActivated(sites_[i].ch);
}

MapPanel::MapPanel(std::shared_ptr<StateStore> state, QWidget* parent)
    : QWidget(parent), state_(std::move(state)) {
    setAttribute(Qt::WA_StyledBackground);  // 自定义控件要这个属性才会画样式表里的底色
    setStyleSheet(QString(
        "QWidget { background-color: %1; color: %2; }"
        "QComboBox { background-color: #F5F5F5; color: #000000; border: 1px solid #ADADAD; padding: 2px 8px; }"
        "QComboBox QAbstractItemView { background-color: #F5F5F5; color: #000000; }"
        "QPushButton { color: %2; background: #1e1e1e; border: 1px solid #444; padding: 3px 10px; }"
        "QToolTip { color: #000000; background-color: #F5F5F5; border: 1px solid #ADADAD; }")
        .arg(theme::BG_PLOT, theme::PLOT_FG));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(4);
    auto* bar = new QHBoxLayout();
    bar->setSpacing(8);
    metric_ = new QComboBox(this);
    metric_->addItems({QStringLiteral("颜色：最近 2 秒发放率"), QStringLiteral("颜色：单元数"),
                       QStringLiteral("颜色：噪声 σ"), QStringLiteral("颜色：信噪比")});
    theme::apply_native_combo_style(metric_);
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
    connect(canvas_, &MapCanvas::channelActivated, this, &MapPanel::channelActivated);
    connect(import, &QPushButton::clicked, this, &MapPanel::import_csv);
    connect(clear_btn_, &QPushButton::clicked, this, [this] {
        map_.clear();
        file_.clear();
        QSettings("IntanRHX", "SpikeSort").remove("channel_map");
        update_note();
    });
    const QString saved = QSettings("IntanRHX", "SpikeSort").value("channel_map").toString();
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
        QSettings("IntanRHX", "SpikeSort").setValue("channel_map", path);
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
        note_->setText(QStringLiteral("没有构型表：按编号每行 32 个排列，位置不代表真实电极。"));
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
    if (const int n = state_->num_channels(); n != last_n_) { last_n_ = n; update_note(); }
    canvas_->refresh(map_, metric_->currentIndex());
}

}  // namespace app
