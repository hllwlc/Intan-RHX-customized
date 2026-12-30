#include "multi_channel_panel.h"
#include "theme.h"

#include <QHBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include "hud.h"
#include "plots.h"
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QSplitter>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

namespace app {

namespace {
constexpr int kMargin = 3;

void grid_shape(int n, int& cols, int& rows) {
    cols = n <= 32 ? 8 : n <= 64 ? 8 : n <= 256 ? 16 : 32;
    rows = std::max(1, (n + cols - 1) / cols);
}

// 每页通道越多，每格越小、画的条数越少，保证 1024 道一屏也能及时刷新。
int waves_per_unit(int page_size) {
    return page_size <= 64 ? 30 : page_size <= 128 ? 15 : page_size <= 256 ? 8 : 4;
}

// fixed > 0 时各格用同一量程，幅值能互相比；quiet：最近 2 秒没放电，波形是旧的，画暗一些。
QImage render_tile(const std::vector<LabeledWave>& waves, int tw, int th, int header, float fixed, bool quiet) {
    QImage img(tw, th, QImage::Format_RGB32);
    img.fill(QColor(theme::BG_PLOT));
    if (waves.empty() || waves.front().waveform.size() < 2) return img;
    QPainter p(&img);
    float scale = 1.0f;
    for (const auto& w : waves)
        for (float v : w.waveform) scale = std::max(scale, std::fabs(v));
    if (fixed > 0) scale = fixed;
    const int dim = quiet ? 3 : 1;
    const float usable_w = tw - 4.0f, usable_h = th - header - 2.0f;
    const float center_y = header + usable_h * 0.5f, half_h = usable_h * 0.46f;
    const int step = std::max(1, static_cast<int>(waves.front().waveform.size() / std::max(8.0f, usable_w)));
    auto draw_wave = [&](const LabeledWave& w) {
        const int n = static_cast<int>(w.waveform.size());
        QPolygonF poly;
        poly.reserve(n / step + 1);
        for (int i = 0; i < n; i += step)
            poly << QPointF(2.0f + usable_w * i / float(n - 1), center_y - std::clamp(w.waveform[i] / scale, -1.05f, 1.05f) * half_h);
        p.drawPolyline(poly);
    };
    p.setPen(QPen(QColor(170, 190, 206, 95 / dim), 1.0));  // 未归类：灰色底层
    for (const auto& w : waves) if (w.unit_id <= 0) draw_wave(w);
    for (const auto& w : waves) {
        if (w.unit_id <= 0) continue;
        QColor c = theme::unit_color(w.unit_id); c.setAlpha(210 / dim);
        p.setPen(QPen(c, 1.0));
        draw_wave(w);
    }
    return img;
}
}  // namespace

ChannelGrid::ChannelGrid(QWidget* parent) : QWidget(parent) {
    setMinimumSize(400, 300);
    setMouseTracking(true);
}

void ChannelGrid::set_tiles(std::vector<Tile> tiles, int cols, int rows) {
    tiles_ = std::move(tiles);
    cols_ = std::max(1, cols);
    rows_ = std::max(1, rows);
    update();
}

int ChannelGrid::tile_at(const QPointF& pos) const {
    const double tw = (width() - 2.0 * kMargin) / cols_, th = (height() - 2.0 * kMargin) / rows_;
    const int col = static_cast<int>(std::floor((pos.x() - kMargin) / tw));
    const int row = static_cast<int>(std::floor((pos.y() - kMargin) / th));
    if (col < 0 || row < 0 || col >= cols_ || row >= rows_) return -1;
    const int i = row * cols_ + col;
    return i < static_cast<int>(tiles_.size()) ? i : -1;
}

void ChannelGrid::mousePressEvent(QMouseEvent* e) {
    const int i = tile_at(e->position());
    if (e->button() == Qt::LeftButton && i >= 0) emit channelSelected(tiles_[i].channel);
}

void ChannelGrid::mouseDoubleClickEvent(QMouseEvent* e) {
    const int i = tile_at(e->position());
    if (i >= 0) emit channelActivated(tiles_[i].channel);
}

void ChannelGrid::mouseMoveEvent(QMouseEvent* e) {
    const int i = tile_at(e->position());
    setToolTip(i < 0 ? QString()
                     : tiles_[i].name + QStringLiteral(" · ") + tiles_[i].info +
                           (tiles_[i].bad ? QStringLiteral(" · 坏道") : QString()) +
                           QStringLiteral("\n单击选中，双击看单通道"));
}

void ChannelGrid::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    if (tiles_.empty()) {
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("暂无波形"));
        return;
    }
    const double tw = (width() - 2.0 * kMargin) / cols_, th = (height() - 2.0 * kMargin) / rows_;
    p.setFont(theme::num_font(tw >= 90 ? 12 : tw >= 45 ? 10 : 8, false));
    const bool label = tw >= 34 && th >= 20;
    for (int i = 0; i < static_cast<int>(tiles_.size()); ++i) {
        const Tile& t = tiles_[i];
        const QRectF r(kMargin + (i % cols_) * tw, kMargin + (i / cols_) * th, tw, th);
        p.drawImage(r, t.image);
        p.setPen(QColor(theme::GRID));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);
        if (t.port_start && i > 0) {  // 换端口：正好换行就整行画一道，不然画在这一格左边和它上方剩下的一行
            p.setPen(QPen(QColor(110, 200, 220, 220), 2));
            p.drawLine(r.topLeft(), QPointF(width() - kMargin, r.top()));
            if (i % cols_) { p.drawLine(r.topLeft(), r.bottomLeft()); p.drawLine(QPointF(kMargin, r.bottom()), r.bottomLeft()); }
        }
        if (t.bad) {  // 坏道：灰斜线
            p.setPen(QColor("#8b9aa8"));
            p.drawLine(r.topLeft(), r.bottomRight());
        }
        if (t.channel == selected_) {
            p.setPen(QPen(QColor(theme::ACCENT_PRIMARY), 2));
            p.drawRect(r.adjusted(1, 1, -1, -1));
        }
        if (!label) continue;
        p.setPen(QColor(theme::PLOT_FG));
        p.drawText(r.adjusted(3, 0, -2, 0), Qt::AlignLeft | Qt::AlignTop, t.name);
        if (tw >= 90) p.drawText(r.adjusted(3, 0, -3, 0), Qt::AlignRight | Qt::AlignTop, t.info);
    }
}

MultiChannelPanel::MultiChannelPanel(std::shared_ptr<StateStore> state, QWidget* parent)
    : QWidget(parent), state_(std::move(state)) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(0);

    auto* splitter = new QSplitter(Qt::Horizontal, this);

    // 左侧：全通道统计
    auto* stats_panel = new Card(QStringLiteral("全部通道"), splitter);
    stats_panel->setMinimumWidth(190);
    stats_panel->setMaximumWidth(260);
    QVBoxLayout* stats_layout = stats_panel->body();
    stats_layout->setSpacing(1);
    const std::vector<std::pair<std::string, QString>> specs = {
        {"total_channels", QStringLiteral("通道总数")},
        {"valid_channels", QStringLiteral("有效通道数")},
        {"abnormal_channels", QStringLiteral("异常通道数")},
        {"sorted_channels", QStringLiteral("已分出单元的通道")},
        {"units", QStringLiteral("单元（合格 / 暂定 / 全部）")},
        {"total_spikes", QStringLiteral("Spike 总数（好道 / 全部）")},
        {"good_rate", QStringLiteral("好道平均发放率")},
        {"global_noise", QStringLiteral("噪声 σ（中位数）")},
        {"global_amplitude", QStringLiteral("波形幅值 99 分位（中位数）")},
        {"global_rms", QStringLiteral("RMS（中位数）")},
        {"global_snr", QStringLiteral("单元信噪比（中位数）")},
    };
    for (const auto& kv : specs) {
        auto* name = new QLabel(kv.second, stats_panel);
        name->setWordWrap(true);
        name->setStyleSheet(QString("color:%1; font-size:12px;").arg(theme::PLOT_MUTED));
        bool is_measure = (kv.first == "global_noise" || kv.first == "global_amplitude" ||
                           kv.first == "global_rms" || kv.first == "global_snr" || kv.first == "good_rate");
        auto* value = new QLabel(is_measure ? QStringLiteral("—") : QStringLiteral("0"), stats_panel);
        value->setWordWrap(true);
        value->setFont(theme::num_font(17));
        value->setStyleSheet(QString("color:%1; font-size:17px;").arg("#eaf4fd"));
        stats_layout->addWidget(name);
        stats_layout->addWidget(value);
        stats_layout->addSpacing(4);
        stat_values_[kv.first] = value;
        stat_labels_[kv.first] = name;
    }
    // 统计描述说明（悬停 tooltip，与原版一致）
    const std::map<std::string, QString> tips = {
        {"global_noise", QStringLiteral("好道噪声 σ（1.4826×MAD，与检波阈值同一口径）的中位数")},
        {"global_amplitude", QStringLiteral("有效通道 |波形| 的 99 分位幅值取中位数")},
        {"global_rms", QStringLiteral("有效通道波形均方根 RMS=sqrt(mean(x²)) 的中位数")},
        {"global_snr", QStringLiteral("好道上放电满 50 次的单元，|平均波谷| ÷ 噪声 σ，取中位数")},
        {"valid_channels", QStringLiteral("有数据且不是坏道的通道")},
        {"abnormal_channels", QStringLiteral("坏道：噪声 σ 远高于（3 倍）或远低于（1/4）多数通道，或没有信号。不进平均值、活跃排名和放电触发。突然多出几十道时，先查接头")},
        {"units", QStringLiteral("合格 = 信噪比 ≥ 4、不贴近阈值、2 毫秒内的短间隔不超过随机期望的一半。\n暂定 = 波形清楚、没有短间隔，但放电还少，等久一点才能定。\n单元是软件分出的波形组，不等于神经元个数")},
        {"good_rate", QStringLiteral("好道峰数 ÷ 本段已分选时长 ÷ 好道数")},
        {"total_spikes", QStringLiteral("本段（上次清除数据或更换算法以来）检测到的峰数")},
    };
    for (const auto& kv : tips) {
        if (stat_labels_.count(kv.first)) stat_labels_[kv.first]->setToolTip(kv.second);
        if (stat_values_.count(kv.first)) stat_values_[kv.first]->setToolTip(kv.second);
    }
    stats_layout->addStretch(1);

    // 右侧：分页网格
    auto* right = new QWidget(splitter);
    auto* right_layout = new QVBoxLayout(right);
    right_layout->setContentsMargins(8, 0, 0, 0);
    right_layout->setSpacing(4);
    grid_ = new ChannelGrid(right);
    right_layout->addWidget(grid_, 1);
    connect(grid_, &ChannelGrid::channelSelected, this, &MultiChannelPanel::channelSelected);
    connect(grid_, &ChannelGrid::channelActivated, this, &MultiChannelPanel::channelActivated);
    auto* bar = new QHBoxLayout();
    bar->setSpacing(8);
    page_label_ = new QLabel(right);
    page_label_->setStyleSheet(QString("color:%1; font-size:12px;").arg(theme::PLOT_MUTED));
    prev_btn_ = new QPushButton(QStringLiteral("◀ 上一页"), right);
    next_btn_ = new QPushButton(QStringLiteral("下一页 ▶"), right);
    connect(prev_btn_, &QPushButton::clicked, this, &MultiChannelPanel::prev_page);
    connect(next_btn_, &QPushButton::clicked, this, &MultiChannelPanel::next_page);
    auto* size_label = new QLabel(QStringLiteral("每页"), right);
    size_label->setStyleSheet(QString("color:%1; font-size:12px;").arg(theme::PLOT_MUTED));
    bar->addWidget(size_label);
    auto* sizes = new QHBoxLayout();
    sizes->setSpacing(2);
    size_group_ = new QButtonGroup(this);
    for (int n : {32, 64, 128, 256, 512, 1024}) {
        auto* b = new QToolButton(right);
        b->setObjectName("Segment");
        b->setText(QString::number(n));
        b->setCheckable(true);
        b->setToolTip(QStringLiteral("每页显示 %1 道").arg(n));
        size_group_->addButton(b, n);
        sizes->addWidget(b);
    }
    size_group_->button(page_size_)->setChecked(true);
    connect(size_group_, &QButtonGroup::idClicked, this, [this](int n) {
        const int old_start = page_ * page_size_;
        page_size_ = n;
        page_ = old_start / page_size_;  // 切换后仍停在原来那批通道
    });
    bar->addLayout(sizes);
    common_check_ = new QCheckBox(QStringLiteral("各格同一量程"), right);
    common_check_->setToolTip(QStringLiteral("不勾：每格按自己的最大值撑满，看形状；勾上：所有格用同一量程，能比较幅值大小"));
    connect(common_check_, &QCheckBox::toggled, this, [this](bool on) { common_ = on; });
    bar->addWidget(common_check_);
    auto* hint = new QLabel(QStringLiteral("暗的波形 = 最近 2 秒没再放电"), right);
    hint->setStyleSheet(QString("color:%1; font-size:11px;").arg(theme::PLOT_MUTED));
    bar->addWidget(hint);
    bar->addStretch(1);
    bar->addWidget(page_label_);
    bar->addWidget(prev_btn_);
    bar->addWidget(next_btn_);
    right_layout->addLayout(bar);

    splitter->addWidget(stats_panel);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 4);
    splitter->setSizes({200, 920});
    root->addWidget(splitter, 1);
    blit_timer_.start();
    bg_thread_ = std::thread([this] { bg_loop(); });
}

MultiChannelPanel::~MultiChannelPanel() {
    bg_stop_ = true;
    if (bg_thread_.joinable()) bg_thread_.join();
}

std::shared_ptr<StateStore> MultiChannelPanel::store() {
    std::lock_guard<std::mutex> lk(bg_mtx_);
    return state_;
}

void MultiChannelPanel::set_state(std::shared_ptr<StateStore> state) {
    std::lock_guard<std::mutex> lk(bg_mtx_);
    state_ = std::move(state);
    bg_has_new_ = false;
}

void MultiChannelPanel::set_channel(int ch) {
    grid_->set_selected(ch);
    if (ch / page_size_ != page_) page_ = ch / page_size_;  // 从别处选了不在这一页的通道，翻过去
}

int MultiChannelPanel::total_pages() const {
    return std::max(1, (state_->num_channels() + page_size_ - 1) / page_size_);
}

void MultiChannelPanel::prev_page() { if (page_ > 0) page_--; }
void MultiChannelPanel::next_page() { if (page_ < total_pages() - 1) page_++; }

void MultiChannelPanel::showEvent(QShowEvent* e) { visible_ = true; QWidget::showEvent(e); }
void MultiChannelPanel::hideEvent(QHideEvent* e) { visible_ = false; QWidget::hideEvent(e); }

// 后台渲染线程：算好统计 + 每格 QImage 存起来，UI 只取结果。页面不可见时不计算。
void MultiChannelPanel::bg_loop() {
    while (!bg_stop_) {
        if (visible_) {
            BgResult r = compute_frame();
            std::lock_guard<std::mutex> lk(bg_mtx_);
            bg_result_ = std::move(r);
            bg_has_new_ = true;
        }
        const int pause = page_size_ > 256 ? 400 : 100;
        for (int t = 0; t < pause && !bg_stop_; t += 50)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

MultiChannelPanel::BgResult MultiChannelPanel::compute_frame() {
    BgResult r;
    const auto st = store();
    const auto shown = st->numbers();
    auto info = st->briefs();
    for (size_t i = 0; i < std::min(info.size(), shown->live.ch.size()); ++i) info[i].rate = shown->live.ch[i].rate;
    const int size = page_size_, total = static_cast<int>(info.size());
    const int pages = std::max(1, (total + size - 1) / size);
    const int page = std::clamp(page_.load(), 0, pages - 1);
    const int start = page * size, end = std::min(start + size, total);
    grid_shape(std::min(size, std::max(1, total)), r.cols, r.rows);
    const int tw = std::clamp(static_cast<int>(tile_w_), 16, 260), th = std::clamp(static_cast<int>(tile_h_), 12, 200);
    const int header = (tw >= 34 && th >= 20) ? (tw >= 90 ? 16 : 12) : 0;
    std::vector<std::vector<LabeledWave>> waves;
    float fixed = 0.0f;
    for (int ch = start; ch < end && !bg_stop_; ++ch) waves.push_back(st->channel_all_unit_waveforms(ch, waves_per_unit(size)));
    if (common_) {  // 取各道最大幅值的 95% 分位，一两道伪迹不把其他格压扁
        std::vector<float> top;
        for (size_t i = 0; i < waves.size(); ++i) {
            float m = 0;
            for (const auto& w : waves[i]) for (float v : w.waveform) m = std::max(m, std::fabs(v));
            if (m > 0 && !info[start + i].bad) top.push_back(m);
        }
        if (!top.empty()) {
            const size_t k = static_cast<size_t>(0.95 * (top.size() - 1));
            std::nth_element(top.begin(), top.begin() + k, top.end());
            fixed = std::max(30.0f, top[k]);
        }
    }
    auto port = [](const std::string& n) { return n.substr(0, n.find('-')); };
    for (int ch = start; ch < start + static_cast<int>(waves.size()) && !bg_stop_; ++ch) {
        ChannelGrid::Tile t;
        t.image = render_tile(waves[ch - start], tw, th, header, fixed, info[ch].rate <= 0);
        t.port_start = ch > 0 && port(info[ch].name) != port(info[ch - 1].name);
        t.channel = ch;
        t.name = QString::fromStdString(info[ch].name);
        t.info = QStringLiteral("%1Hz %2单元").arg(info[ch].rate, 0, 'f', info[ch].rate < 100 ? 1 : 0).arg(info[ch].units);
        t.bad = info[ch].bad;
        r.tiles.push_back(std::move(t));
    }
    r.page = page; r.pages = pages; r.start = start; r.end = end; r.valid = true;
    return r;
}

void MultiChannelPanel::blit_result(BgResult& r) {
    tile_w_ = float(grid_->width()) / r.cols;
    tile_h_ = float(grid_->height()) / r.rows;
    const QString first = r.tiles.empty() ? QString() : r.tiles.front().name;
    const QString last = r.tiles.empty() ? QString() : r.tiles.back().name;
    grid_->set_tiles(std::move(r.tiles), r.cols, r.rows);
    page_label_->setText((r.pages > 1 ? QStringLiteral("第 %1 / %2 页 · ").arg(r.page + 1).arg(r.pages) : QString()) + QStringLiteral("%1 至 %2").arg(first, last));
    prev_btn_->setEnabled(r.page > 0);
    next_btn_->setEnabled(r.page < r.pages - 1);
    prev_btn_->setVisible(r.pages > 1);
    next_btn_->setVisible(r.pages > 1);
}

void MultiChannelPanel::show_stats(const GlobalStats& s) {
    stat_values_["total_channels"]->setText(QString::number(s.total_channels));
    stat_values_["valid_channels"]->setText(QString::number(s.valid_channels));
    stat_values_["abnormal_channels"]->setText(QString::number(s.abnormal_channels));
    stat_values_["total_spikes"]->setText(QStringLiteral("%1 / %2").arg(s.good_spikes).arg(s.total_spikes));
    stat_values_["sorted_channels"]->setText(QString::number(s.sorted_channels));
    stat_values_["units"]->setText(QStringLiteral("%1 / %2 / %3").arg(s.units_good).arg(s.units_provisional).arg(s.units_total));
    stat_values_["good_rate"]->setText(QStringLiteral("%1 Hz").arg(s.good_rate_hz, 0, 'f', 1));
    stat_values_["global_noise"]->setText(QString("%1 µV").arg(s.global_noise, 0, 'f', 1));
    stat_values_["global_amplitude"]->setText(QString("%1 µV").arg(s.global_amplitude, 0, 'f', 1));
    stat_values_["global_rms"]->setText(QString("%1 µV").arg(s.global_rms, 0, 'f', 1));
    stat_values_["global_snr"]->setText(QString("%1").arg(s.global_snr, 0, 'f', 2));
}

void MultiChannelPanel::refresh() {
    show_stats(state_->numbers()->stats);  // 和底栏、总览用同一份；不等后台画完这一页
    // UI 线程只取后台算好的结果 blit（QImage→QPixmap），不做重计算。
    if (blit_timer_.elapsed() < 100) return;
    blit_timer_.restart();
    BgResult r;
    {
        std::lock_guard<std::mutex> lk(bg_mtx_);
        if (!bg_has_new_) return;
        r = std::move(bg_result_);
        bg_has_new_ = false;
    }
    if (r.valid) blit_result(r);
}

}  // namespace app
