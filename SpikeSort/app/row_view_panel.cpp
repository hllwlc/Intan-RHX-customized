#include "row_view_panel.h"

#include <QButtonGroup>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <map>

#include "hud.h"
#include "overview_panel.h"
#include "plots.h"
#include "theme.h"

namespace app {

namespace {
constexpr int kRowHeight = 176;

// 格子里放不下全名：B-031 写成 B31，端口字母不能丢，否则第 32 格看不出是 B-000。
QString short_label(const std::string& name) {
    const QString s = QString::fromStdString(name);
    const int dash = static_cast<int>(s.indexOf('-'));
    bool ok = false;
    const int n = s.mid(dash + 1).toInt(&ok);
    return dash > 0 && ok ? s.left(dash) + QString::number(n) : s;
}

}  // namespace

// ---- HeatmapCanvas ----
HeatmapCanvas::HeatmapCanvas(std::shared_ptr<StateStore> state, QWidget* parent)
    : QWidget(parent), state_(std::move(state)) {
    setMinimumHeight(220);
    setMouseTracking(true);
}

void HeatmapCanvas::refresh() {
    rates_ = state_->all_rates();
    units_ = state_->all_unit_counts();
    bad_ = state_->bad_channels();
    if (auto names = state_->channel_names(); names != names_) {
        names_ = std::move(names);
        labels_.clear();
        for (const auto& n : names_) labels_.push_back(short_label(n));
        place_cells();
    }
    update();
}

void HeatmapCanvas::resizeEvent(QResizeEvent*) { place_cells(); }

// 每个端口一块，块上写端口字母；道数多时两块一排，1024 道也看得出哪一片是哪个口。
void HeatmapCanvas::place_cells() {
    cells_.assign(names_.size(), QRectF());
    ports_.clear();
    std::map<std::string, std::vector<int>> group;
    for (size_t i = 0; i < names_.size(); ++i) group[names_[i].substr(0, names_[i].find('-'))].push_back(static_cast<int>(i));
    if (group.empty()) return;
    size_t largest = 0;
    for (const auto& g : group) largest = std::max(largest, g.second.size());
    const int cols = names_.size() <= 64 || largest <= 32 ? 8 : 16, rows = static_cast<int>((largest + cols - 1) / cols);
    const int across = group.size() >= 4 ? 2 : 1, down = static_cast<int>((group.size() + across - 1) / across);
    const double head = group.size() > 1 ? 15 : 0, gap = 8;
    const double bw = (width() - gap * (across - 1)) / across, bh = static_cast<double>(height()) / down;
    const double w = bw / cols, h = (bh - head - (down > 1 ? 3 : 0)) / rows;
    int k = 0;
    for (const auto& g : group) {
        const double x0 = (k % across) * (bw + gap), y0 = (k / across) * bh;
        if (head > 0) ports_.push_back({QString::fromStdString(g.first), QRectF(x0, y0, bw, head)});
        for (size_t i = 0; i < g.second.size(); ++i)
            cells_[g.second[i]] = QRectF(x0 + (i % cols) * w, y0 + head + static_cast<double>(i / cols) * h, w, h);
        ++k;
    }
}

void HeatmapCanvas::set_active(const std::vector<int>& chans) {
    active_.clear();
    for (int ch : chans) active_.insert(ch);
    update();
}

int HeatmapCanvas::channel_at(const QPoint& pos) const {
    for (size_t i = 0; i < cells_.size(); ++i) if (cells_[i].contains(QPointF(pos))) return static_cast<int>(i);
    return -1;
}

void HeatmapCanvas::mouseMoveEvent(QMouseEvent* event) {
    const int ch = channel_at(event->pos());
    if (ch < 0 || ch >= static_cast<int>(rates_.size())) { setToolTip(QString()); return; }
    setToolTip(QStringLiteral("%1 · %2 Hz · %3 个单元%4")
                   .arg(QString::fromStdString(state_->channel_name(ch)))
                   .arg(rates_[ch], 0, 'f', 1).arg(units_[ch])
                   .arg(bad_[ch] ? QStringLiteral(" · 坏道，不参与排名和平均") : QString()));
}

void HeatmapCanvas::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    int ch = channel_at(event->pos());
    if (ch >= 0) emit channelClicked(ch, event->modifiers() & Qt::ShiftModifier);
}

void HeatmapCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    float max_rate = 10.0f;
    for (size_t i = 0; i < rates_.size(); ++i)
        if (!bad_[i]) max_rate = std::max(max_rate, rates_[i]);  // 坏道不抬高色标上限
    p.setFont(theme::font(11));
    p.setPen(QColor("#b4c8d9"));
    for (const auto& q : ports_) p.drawText(q.second, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("端口 ") + q.first);
    for (size_t ch = 0; ch < std::min(cells_.size(), rates_.size()); ++ch) {
        const double w = cells_[ch].width(), h = cells_[ch].height(), pad = w > 14 ? 1.5 : 0.5;
        const QRectF rect = cells_[ch].adjusted(pad, pad, -pad, -pad);
        const bool bad = bad_[ch];
        const QColor fill = bad ? QColor("#39444f") : theme::heat_color(std::clamp(rates_[ch] / max_rate, 0.0f, 1.0f));
        p.fillRect(rect, fill);
        const bool active = active_.count(static_cast<int>(ch)) > 0;
        if (active || w > 14) {
            p.setBrush(Qt::NoBrush);
            p.setPen(active ? QPen(QColor(theme::ACCENT_PRIMARY), w > 14 ? 2.0 : 1.4) : QPen(QColor(theme::BORDER_COLOR), 1.0));
            p.drawRect(rect);
        }
        if (bad) { p.setPen(QPen(QColor("#9aa9b7"), 1)); p.drawLine(rect.topLeft(), rect.bottomRight()); }  // 坏道加斜线，不只靠颜色
        p.setPen(theme::ink_on(fill));
        const bool number = w >= 22 && h >= 18, badge = w >= 25 && h >= 34 && units_[ch] > 0;
        if (number) {
            p.setFont(theme::num_font(std::clamp(static_cast<int>(w * 0.42), 10, 14)));
            p.drawText(rect.adjusted(0, badge ? 2 : 0, 0, badge ? -h * 0.42 : 0), Qt::AlignCenter, labels_[ch]);
        }
        if (badge) {
            p.setFont(theme::font(9));
            p.drawText(rect.adjusted(-2, h * 0.45, 2, -1), Qt::AlignCenter, QStringLiteral("%1单元").arg(units_[ch]));
        }
    }
}

// ---- ChannelRow ----
ChannelRow::ChannelRow(QWidget* parent) : QWidget(parent) {
    setFixedHeight(kRowHeight);
    setToolTip(QStringLiteral("单击选中，双击看单通道"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    card_ = new Card(QString(), this);
    root->addWidget(card_);
    auto* body = new QHBoxLayout();
    body->setSpacing(6);
    scope_ = new ScopePlot(card_);
    overlay_ = new OverlayPlot(card_);
    overlay_->setFixedWidth(196);
    feature_ = new FeaturePlot(card_);
    feature_->setFixedWidth(172);
    table_ = new UnitTable(card_);
    table_->setFixedWidth(348);
    body->addWidget(scope_, 1);
    body->addWidget(overlay_);
    body->addWidget(feature_);
    body->addWidget(table_);
    card_->body()->addLayout(body, 1);
}
void ChannelRow::mousePressEvent(QMouseEvent* e) { if (e->button() == Qt::LeftButton) emit channelSelected(channel_); }
void ChannelRow::mouseDoubleClickEvent(QMouseEvent*) { emit channelActivated(channel_); }

void ChannelRow::refresh(const StateStore& st) {
    const bool bad = st.channel_bad(channel_);
    card_->set_title(QString::fromStdString(st.channel_name(channel_)));
    const auto shown = st.numbers();
    const float rate = channel_ < static_cast<int>(shown->live.ch.size()) ? shown->live.ch[channel_].rate : 0.0f;
    card_->set_note(QStringLiteral("%1 Hz · 噪声 %2 µV%3").arg(rate, 0, 'f', 1).arg(st.channel_noise(channel_).sigma, 0, 'f', 1)
                        .arg(bad ? QStringLiteral(" · 坏道") : QString()));
    scope_->set_data(st.scope(channel_, 15000));
    overlay_->set_threshold(st.channel_threshold(channel_, -50.0f));
    overlay_->set_waves(st.channel_all_unit_waveforms(channel_, 15), st.raw_time(), st.sample_rate());
    feature_->set_waves(st.channel_detail(channel_, 200));
    table_->set_units(st.unit_summaries(channel_), bad);
}

// ---- RowViewPanel ----
RowViewPanel::RowViewPanel(std::shared_ptr<StateStore> state, QWidget* parent) : QWidget(parent), state_(std::move(state)) {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(8);
    heat_card_ = new Card(QStringLiteral("全部通道"), this);
    heat_card_->setFixedWidth(252);
    heatmap_ = new HeatmapCanvas(state_, heat_card_);
    heat_card_->body()->addWidget(heatmap_, 1);
    auto* grid = new QGridLayout();
    grid->setSpacing(6);
    buttons_ = new QButtonGroup(this);
    const std::pair<Filter, QString> items[] = {
        {Filter::Active, QStringLiteral("最活跃")}, {Filter::Sorted, QStringLiteral("已分出单元")}, {Filter::Good, QStringLiteral("有合格单元")},
        {Filter::Starred, QStringLiteral("★ 关注")}, {Filter::First, QStringLiteral("按编号")},
    };
    int k = 0;
    for (const auto& it : items) {
        auto* b = new QPushButton(it.second, heat_card_);
        b->setCheckable(true);
        buttons_->addButton(b, static_cast<int>(it.first));
        grid->addWidget(b, k / 2, k % 2);
        ++k;
    }
    connect(buttons_, &QButtonGroup::idClicked, this, [this](int id) { set_filter(static_cast<Filter>(id)); });
    heat_card_->body()->addLayout(grid);
    hint_ = new QLabel(heat_card_);
    hint_->setWordWrap(true);
    hint_->setStyleSheet(QString("color:%1; font-size:11px;").arg(theme::TEXT_MUTED));
    heat_card_->body()->addWidget(hint_);
    root->addWidget(heat_card_);
    scroll_ = new QScrollArea(this);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    host_ = new QWidget(scroll_);
    list_ = new QVBoxLayout(host_);
    list_->setContentsMargins(0, 0, 4, 0);
    list_->setSpacing(8);
    empty_ = new QLabel(host_);
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setStyleSheet(QString("color:%1; font-size:14px;").arg(theme::TEXT_MUTED));
    list_->addWidget(empty_, 1);
    list_->addStretch(0);
    scroll_->setWidget(host_);
    root->addWidget(scroll_, 1);
    connect(heatmap_, &HeatmapCanvas::channelClicked, this, &RowViewPanel::pick);
    set_filter(Filter::Active);
}

void RowViewPanel::set_state(std::shared_ptr<StateStore> state) {
    state_ = std::move(state);
    heatmap_->set_state(state_);
    timer_.invalidate();
    rank_timer_.invalidate();
}
void RowViewPanel::set_starred(std::vector<int> chans) { starred_ = std::move(chans); rank_timer_.invalidate(); }
QString RowViewPanel::hint() const { return hint_->text(); }

void RowViewPanel::set_filter(Filter f) {
    filter_ = f;
    if (auto* b = buttons_->button(static_cast<int>(f))) b->setChecked(true);
    else if (auto* on = buttons_->checkedButton()) {  // 点选状态没有对应按钮：全部弹起
        buttons_->setExclusive(false);
        on->setChecked(false);
        buttons_->setExclusive(true);
    }
    apply_filter();
    scroll_->verticalScrollBar()->setValue(0);
}

// 普通点击在当前显示的基础上增减，Shift 点击只看这一道。
void RowViewPanel::pick(int ch, bool only) {
    if (filter_ != Filter::Picked) picked_ = shown_;
    if (only) picked_ = {ch};
    else {
        const auto it = std::find(picked_.begin(), picked_.end(), ch);
        if (it != picked_.end()) picked_.erase(it);
        else {
            picked_.push_back(ch);
            if (static_cast<int>(picked_.size()) > kMaxRows) picked_.erase(picked_.begin());
        }
    }
    set_filter(Filter::Picked);
    if (std::find(picked_.begin(), picked_.end(), ch) != picked_.end()) emit channelSelected(ch);
}

void RowViewPanel::apply_filter() {
    rank_timer_.restart();
    const LiveFrame f = state_->live();
    const int n = static_cast<int>(f.ch.size());
    std::vector<int> want;
    size_t matched = 0;
    QString what, none;
    switch (filter_) {
    case Filter::First:
        for (int i = 0; i < n; ++i) want.push_back(i);
        what = QStringLiteral("按编号排列");
        break;
    case Filter::Active:
        for (int i = 0; i < n; ++i) if (!f.ch[i].bad && f.ch[i].rate > 0) want.push_back(i);
        std::stable_sort(want.begin(), want.end(), [&](int a, int b) { return f.ch[a].rate > f.ch[b].rate; });
        what = QStringLiteral("最近 2 秒发放率最高的好道，每 3 秒重排一次");
        none = QStringLiteral("最近 2 秒没有好道在放电");
        break;
    case Filter::Sorted:
        for (int i = 0; i < n; ++i) if (!f.ch[i].bad && f.ch[i].units > 0) want.push_back(i);
        what = QStringLiteral("已分出单元的好道");
        none = QStringLiteral("还没有通道分出单元");
        break;
    case Filter::Good:
        for (int i = 0; i < n; ++i) {
            if (f.ch[i].bad || f.ch[i].units == 0) continue;
            const auto units = state_->unit_summaries(i);
            if (std::any_of(units.begin(), units.end(), [](const UnitSummary& u) { return u.uid > 0 && u.grade == UnitGrade::Good; })) want.push_back(i);
        }
        what = QStringLiteral("至少有一个合格单元的通道");
        none = QStringLiteral("还没有合格的单元。放电满 50 次、间隔样本够了才会评为合格");
        break;
    case Filter::Starred:
        for (int c : starred_) if (c >= 0 && c < n) want.push_back(c);
        what = QStringLiteral("加了 ★ 的通道");
        none = QStringLiteral("还没有关注的通道。选中一个通道后点上方的 ☆，或按 S 键");
        break;
    case Filter::Picked:
        for (int c : picked_) if (c >= 0 && c < n) want.push_back(c);
        std::sort(want.begin(), want.end());
        what = QStringLiteral("在左边点选的通道");
        none = QStringLiteral("没有选中的通道，点左边的方块添加");
        break;
    }
    matched = want.size();
    if (want.size() > size_t(kMaxRows)) want.resize(kMaxRows);
    shown_ = want;
    while (rows_.size() < shown_.size()) {
        auto* r = new ChannelRow(host_);
        connect(r, &ChannelRow::channelSelected, this, &RowViewPanel::channelSelected);
        connect(r, &ChannelRow::channelActivated, this, &RowViewPanel::channelActivated);
        list_->insertWidget(static_cast<int>(rows_.size()), r);
        rows_.push_back(r);
    }
    for (size_t i = 0; i < rows_.size(); ++i) {
        rows_[i]->setVisible(i < shown_.size());
        if (i < shown_.size()) rows_[i]->set_channel(shown_[i]);
    }
    empty_->setText(none);
    empty_->setVisible(shown_.empty());
    hint_->setText(QStringLiteral("%1。共 %2 道%3\n单击方块增减，Shift+单击只看这一道")
                       .arg(what).arg(matched).arg(matched > shown_.size() ? QStringLiteral("，显示前 %1 道").arg(shown_.size()) : QString()));
    heatmap_->set_active(shown_);
}

void RowViewPanel::refresh() {
    // 看得见的几行轮流画，每次只画一两行、约 0.2 秒轮完一圈：一起画会让界面（和跑在界面线程上的采集）停顿太久。
    const QRect view(0, scroll_->verticalScrollBar()->value(), scroll_->viewport()->width(), scroll_->viewport()->height());
    std::vector<size_t> seen;
    for (size_t i = 0; i < shown_.size(); ++i)
        if (rows_[i]->height() == 0 || rows_[i]->geometry().intersects(view)) seen.push_back(i);
    for (size_t k = 0; k < (seen.size() + 4) / 5; ++k) rows_[seen[turn_++ % seen.size()]]->refresh(*state_);

    if (timer_.isValid() && timer_.elapsed() < 180) return;
    timer_.restart();
    if (auto names = state_->channel_names(); names != names_) {  // 换了头台，旧的点选作废
        names_ = std::move(names);
        picked_.clear();
        if (filter_ == Filter::Picked) filter_ = Filter::Active;
        set_filter(filter_);
    }
    const bool live = filter_ != Filter::Picked && filter_ != Filter::First;
    if (!rank_timer_.isValid() || (live && rank_timer_.elapsed() > 3000)) apply_filter();
    heat_card_->set_note(QStringLiteral("%1 道 · 颜色为发放率").arg(names_.size()));
    heatmap_->refresh();
}

}  // namespace app
