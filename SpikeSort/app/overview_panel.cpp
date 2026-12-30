#include "overview_panel.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "array_scene.h"
#include "hud.h"
#include "live_raster.h"
#include "plots.h"
#include "theme.h"

namespace app {

namespace {
constexpr float kActiveHz = 0.5f;  // 最近 2 秒至少一次放电

// 评定的短写与符号；符号不同，不只靠颜色。
struct GradeLook { QString text; QColor color; };
GradeLook look(UnitGrade g) {
    switch (g) {
    case UnitGrade::Good: return {QStringLiteral("✓ 合格"), QColor(theme::ACCENT_PRIMARY)};
    case UnitGrade::Provisional: return {QStringLiteral("暂定合格"), QColor("#9fd8ff")};
    case UnitGrade::Multi: return {QStringLiteral("≈ 可能混多个来源"), QColor(theme::ACCENT_AMBER)};
    case UnitGrade::NearThreshold: return {QStringLiteral("▽ 贴近阈值"), QColor(theme::ACCENT_AMBER)};
    case UnitGrade::BadChannel: return {QStringLiteral("× 坏道"), QColor("#9aa9b7")};
    default: return {QStringLiteral("样本不足"), QColor("#9fb4c6")};
    }
}
}  // namespace

// ---- UnitTable ----
UnitTable::UnitTable(QWidget* parent) : QWidget(parent) { setMinimumHeight(104); }

void UnitTable::set_units(std::vector<UnitSummary> units, bool bad) {
    units_ = std::move(units);
    // 有编号的在前，未归类放最后
    std::stable_sort(units_.begin(), units_.end(), [](const UnitSummary& a, const UnitSummary& b) { return (a.uid > 0) > (b.uid > 0); });
    bad_ = bad;
    update();
}

void UnitTable::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double x[] = {8, 58, 126, 178, 252};
    p.setFont(theme::font(11));
    p.setPen(QColor(theme::TEXT_MUTED));
    const QString heads[] = {QStringLiteral("单元"), QStringLiteral("平均发放"), QStringLiteral("信噪比"), QStringLiteral("<2ms 间隔"), QStringLiteral("评定")};
    for (int i = 0; i < 5; ++i) p.drawText(QRectF(x[i], 0, 90, 16), Qt::AlignLeft | Qt::AlignVCenter, heads[i]);
    p.setPen(QColor(theme::BORDER_COLOR));
    p.drawLine(QPointF(4, 18), QPointF(width() - 4, 18));
    if (units_.empty()) {
        hud::placeholder(p, QRectF(0, 20, width(), height() - 20), bad_ ? QStringLiteral("这一道判为坏道，不参与统计") : QStringLiteral("还没有检出放电"));
        return;
    }
    const double rh = 19;
    const int room = std::max(1, static_cast<int>((height() - 20) / rh));
    const int shown = std::min<int>(room, static_cast<int>(units_.size()));
    for (int i = 0; i < shown; ++i) {
        const UnitSummary& u = units_[i];
        const double y = 20 + i * rh;
        if (i % 2 == 0) p.fillRect(QRectF(2, y, width() - 4, rh), QColor(255, 255, 255, 9));
        const QColor c = theme::unit_color(u.uid);
        draw_unit_marker(p, u.uid, QPointF(x[0] + 6, y + rh / 2), 4.6, c);
        p.setFont(theme::num_font(13));
        p.setPen(QColor("#eaf4fd"));
        p.drawText(QRectF(x[0] + 17, y, 40, rh), Qt::AlignLeft | Qt::AlignVCenter, u.uid > 0 ? QStringLiteral("U%1").arg(u.uid) : QString());
        p.drawText(QRectF(x[1], y, 66, rh), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("%1 Hz").arg(u.rate_hz, 0, 'f', 1));
        p.setFont(theme::num_font(13, false));
        if (u.uid > 0) {
            p.drawText(QRectF(x[2], y, 50, rh), Qt::AlignLeft | Qt::AlignVCenter, QString::number(u.snr, 'f', 1));
            p.drawText(QRectF(x[3], y, 72, rh), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("%1/%2").arg(u.isi_short).arg(u.isi_pairs));
        }
        const GradeLook g = u.uid > 0 ? look(u.grade) : GradeLook{QStringLiteral("未归类，不算单元"), QColor("#9fb4c6")};
        p.setFont(theme::font(11));
        p.setPen(g.color);
        p.drawText(QRectF(u.uid > 0 ? x[4] : x[2], y, width() - (u.uid > 0 ? x[4] : x[2]) - 4, rh), Qt::AlignLeft | Qt::AlignVCenter, g.text);
    }
    if (shown < static_cast<int>(units_.size())) {
        p.setFont(theme::font(10));
        p.setPen(QColor(theme::TEXT_MUTED));
        p.drawText(QRectF(0, height() - 13, width() - 6, 13), Qt::AlignRight, QStringLiteral("还有 %1 个，见单通道页").arg(units_.size() - shown));
    }
}

// ---- ActivityList ----
ActivityList::ActivityList(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(96);
    setCursor(Qt::PointingHandCursor);
    setToolTip(QStringLiteral("最近 2 秒发放率最高的通道（不含坏道），右边是最近 30 秒走势。单击选中，双击看单通道"));
}
int ActivityList::visible_rows() const { return std::max(3, height() / 21); }
void ActivityList::set_rows(std::vector<Row> rows) { rows_ = std::move(rows); update(); }
int ActivityList::row_at(double y) const {
    const int i = static_cast<int>(y / 21);
    return i >= 0 && i < static_cast<int>(rows_.size()) ? i : -1;
}
void ActivityList::mousePressEvent(QMouseEvent* e) { const int i = row_at(e->position().y()); if (i >= 0) emit channelSelected(rows_[i].ch); }
void ActivityList::mouseDoubleClickEvent(QMouseEvent* e) { const int i = row_at(e->position().y()); if (i >= 0) emit channelActivated(rows_[i].ch); }

void ActivityList::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (rows_.empty()) { hud::placeholder(p, rect(), QStringLiteral("最近 2 秒没有好道在放电")); return; }
    const float top = std::max(1.0f, rows_.front().rate);
    const double w = width();
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        const Row& r = rows_[i];
        const QRectF line(0, i * 21, w, 20);
        if (line.bottom() > height()) break;
        if (r.ch == selected_) {
            p.setPen(QPen(QColor(theme::ACCENT_PRIMARY), 1));
            p.setBrush(QColor(101, 244, 218, 26));
            p.drawRoundedRect(line.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
        }
        p.setFont(theme::num_font(13));
        p.setPen(QColor("#eaf4fd"));
        p.drawText(QRectF(8, line.top(), 54, 20), Qt::AlignLeft | Qt::AlignVCenter, r.name);
        const double bx = 62, bw = std::max(30.0, w * 0.34);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 14));
        p.drawRoundedRect(QRectF(bx, line.top() + 7, bw, 7), 3, 3);
        QLinearGradient g(bx, 0, bx + bw, 0);
        g.setColorAt(0, QColor("#1c7f8d"));
        g.setColorAt(1, QColor(theme::ACCENT_PRIMARY));
        p.setBrush(g);
        p.drawRoundedRect(QRectF(bx, line.top() + 7, std::max(3.0, bw * r.rate / top), 7), 3, 3);
        p.setPen(QColor("#dce8f4"));
        p.setFont(theme::num_font(12));
        p.drawText(QRectF(bx + bw + 6, line.top(), 58, 20), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("%1 Hz").arg(r.rate, 0, 'f', r.rate < 100 ? 1 : 0));
        const double sx = bx + bw + 66;
        if (w - sx > 86) {
            p.setFont(theme::font(11));
            p.setPen(QColor(theme::TEXT_MUTED));
            p.drawText(QRectF(sx, line.top(), 46, 20), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("%1 单元").arg(r.units));
        }
        const double tx = sx + (w - sx > 86 ? 48 : 0), tw = w - tx - 8;
        if (tw > 24 && r.trend.size() > 1) {
            float hi = 1.0f;
            for (float v : r.trend) hi = std::max(hi, v);
            QPainterPath path;
            bool pen = false;
            for (size_t k = 0; k < r.trend.size(); ++k) {
                if (r.trend[k] < 0) { pen = false; continue; }
                const QPointF at(tx + tw * k / (r.trend.size() - 1), line.bottom() - 4 - 13 * r.trend[k] / hi);
                if (pen) path.lineTo(at); else path.moveTo(at);
                pen = true;
            }
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor("#73bafa"), 1.2));
            p.drawPath(path);
        }
    }
}

// ---- OverviewPanel ----
OverviewPanel::OverviewPanel(std::shared_ptr<StateStore> state, QWidget* parent) : QWidget(parent), state_(std::move(state)) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(8);

    auto* kpis = new QHBoxLayout();
    kpis->setSpacing(8);
    rate_ = new KpiTile(QStringLiteral("全阵列合计发放"), this);
    active_ = new KpiTile(QStringLiteral("正在放电的通道"), this);
    units_ = new KpiTile(QStringLiteral("分出的单元"), this);
    noise_ = new KpiTile(QStringLiteral("噪声 σ（中位数）"), this);
    bad_ = new KpiTile(QStringLiteral("坏道"), this);
    health_ = new KpiTile(QStringLiteral("丢失的数据块"), this);
    units_->setToolTip(QStringLiteral("单元是软件按波形分出的组，不等于神经元个数。\n合格 = 信噪比 ≥ 4、不贴近阈值、2 毫秒内的短间隔不超过随机期望的一半；\n暂定 = 波形清楚、没有短间隔，但放电还少，要再等等"));
    noise_->setToolTip(QStringLiteral("各好道噪声 σ（1.4826 × 中位绝对偏差）的中位数。\nRMS 是滤波后波形的均方根；单元信噪比 = |平均波谷| ÷ 噪声 σ"));
    bad_->setToolTip(QStringLiteral("噪声明显偏离其他通道，或几乎没有信号。坏道单独列出，不进平均值、活跃榜和放电触发"));
    health_->setToolTip(QStringLiteral("分选来不及算时会丢掉最旧的数据块，只影响本窗口的统计，不影响 RHX 录盘"));
    for (KpiTile* t : {rate_, active_, units_, noise_, bad_, health_}) kpis->addWidget(t, 1);
    root->addLayout(kpis);

    auto* columns = new QHBoxLayout();
    columns->setSpacing(8);
    auto* left = new QVBoxLayout();
    left->setSpacing(8);

    auto* scene_card = new Card(QStringLiteral("电极阵列"), this);
    scene_card->set_note(QStringLiteral("拖动旋转 · 滚轮缩放 · 单击选通道 · 双击看细节"));
    auto tool = [&](Card* c, const QString& text, const QString& tip, bool check) {
        auto* b = new QToolButton(c);
        b->setText(text);
        b->setToolTip(tip);
        b->setCheckable(check);
        c->header()->addWidget(b);
        return b;
    };
    orbit_btn_ = tool(scene_card, QStringLiteral("自动旋转"), QStringLiteral("慢慢绕着阵列转，演示时用"), true);
    top_btn_ = tool(scene_card, QStringLiteral("俯视"), QStringLiteral("从正上方看，柱子不会互相挡住"), false);
    reset_btn_ = tool(scene_card, QStringLiteral("复位"), QStringLiteral("回到初始视角"), false);
    scene_ = new ArrayScene(scene_card);
    scene_card->body()->addWidget(scene_, 1);
    connect(orbit_btn_, &QToolButton::toggled, this, [this](bool on) { scene_->set_orbit(on); });
    connect(top_btn_, &QToolButton::clicked, this, [this] { orbit_btn_->setChecked(false); scene_->set_top_view(); });
    connect(reset_btn_, &QToolButton::clicked, this, [this] { scene_->reset_view(); });
    connect(scene_, &ArrayScene::channelSelected, this, &OverviewPanel::channelSelected);
    connect(scene_, &ArrayScene::channelActivated, this, &OverviewPanel::channelActivated);
    left->addWidget(scene_card, 58);

    auto* raster_card = new Card(QStringLiteral("放电点阵"), this);
    raster_card->set_note(QStringLiteral("每行一个通道，每条短线一次放电；彩色 = 已归类到单元，灰白 = 未归类"));
    window_combo_ = new QComboBox(raster_card);
    for (int s : {5, 10, 30, 60}) window_combo_->addItem(QStringLiteral("最近 %1 秒").arg(s), s);
    window_combo_->setCurrentIndex(1);
    raster_card->header()->addWidget(window_combo_);
    raster_ = new LiveRaster(state_, raster_card);
    raster_card->body()->addWidget(raster_, 1);
    connect(window_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) { raster_->set_window(window_combo_->itemData(i).toInt()); });
    connect(raster_, &LiveRaster::channelSelected, this, &OverviewPanel::channelSelected);
    connect(raster_, &LiveRaster::channelActivated, this, &OverviewPanel::channelActivated);
    left->addWidget(raster_card, 42);
    columns->addLayout(left, 1);

    auto* right = new QVBoxLayout();
    right->setSpacing(8);
    focus_ = new Card(QStringLiteral("当前通道"), this);
    focus_->setFixedWidth(404);
    auto* more = new QToolButton(focus_);
    more->setText(QStringLiteral("看细节 ›"));
    more->setToolTip(QStringLiteral("打开单通道页"));
    connect(more, &QToolButton::clicked, this, [this] { emit channelActivated(channel_); });
    focus_->header()->addWidget(more);
    scope_ = new ScopePlot(focus_);
    focus_->body()->addWidget(scope_, 26);
    scope_->set_threshold_editable(true);
    scope_->setToolTip(QStringLiteral("按住橙色阈值线可以上下拖"));
    connect(scope_, &ScopePlot::thresholdDragged, this, &OverviewPanel::thresholdDragged);
    auto* pair = new QHBoxLayout();
    pair->setSpacing(6);
    overlay_ = new OverlayPlot(focus_);
    overlay_->set_title(QStringLiteral("放电波形（粗线为平均）"));
    feature_ = new FeaturePlot(focus_);
    feature_->set_title(QStringLiteral("三维特征（可拖动）"));
    pair->addWidget(overlay_, 1);
    pair->addWidget(feature_, 1);
    focus_->body()->addLayout(pair, 44);
    table_ = new UnitTable(focus_);
    focus_->body()->addWidget(table_, 0);
    right->addWidget(focus_, 70);

    list_card_ = new Card(QStringLiteral("活跃榜"), this);
    list_card_->set_note(QStringLiteral("最近 2 秒发放率，好道"));
    list_card_->setFixedWidth(404);
    list_ = new ActivityList(list_card_);
    list_card_->body()->addWidget(list_, 1);
    connect(list_, &ActivityList::channelSelected, this, &OverviewPanel::channelSelected);
    connect(list_, &ActivityList::channelActivated, this, &OverviewPanel::channelActivated);
    right->addWidget(list_card_, 30);
    columns->addLayout(right);
    root->addLayout(columns, 1);
    rebuild_channels();
}

// 屏幕矮的时候先保当前通道的细节，活跃榜让位（逐通道页里也有「最活跃」）。
// 矮屏让位：先收活跃榜，再收指标条，阵列、点阵和当前通道始终留着。
void OverviewPanel::resizeEvent(QResizeEvent*) {
    list_card_->setVisible(height() >= 690);
    for (KpiTile* t : {rate_, active_, units_, noise_, bad_, health_}) t->setVisible(height() >= 500);
}

void OverviewPanel::set_state(std::shared_ptr<StateStore> state) {
    state_ = std::move(state);
    raster_->set_state(state_);
    mid_.invalidate();
}

void OverviewPanel::set_map(const ChannelMap& map) { map_ = map; rebuild_channels(); }
void OverviewPanel::set_trigger(int line, bool rising) { raster_->set_trigger(line, rising); }

void OverviewPanel::rebuild_channels() {
    names_ = state_->channel_names();
    scene_->set_channels(names_, map_);
    scene_->set_selected(channel_);
}

void OverviewPanel::set_channel(int ch) {
    channel_ = ch;
    scene_->set_selected(ch);
    raster_->set_selected(ch);
    list_->set_selected(ch);
    mid_.invalidate();
}

void OverviewPanel::set_health(double latency_ms, int queued, qint64 dropped) {
    dropped_ = dropped;
    health_text_ = QStringLiteral("每块算 %1 ms · 积压 %2 块").arg(latency_ms, 0, 'f', 2).arg(queued);
}

void OverviewPanel::refresh_numbers(const Numbers& n) {
    const GlobalStats& g = n.stats;
    const LiveFrame& f = n.live;
    int active = 0;
    float sum = 0;
    for (const auto& c : f.ch) if (!c.bad) { active += c.rate >= kActiveHz; sum += c.rate; }
    rate_->set(hud::compact(sum), QStringLiteral("次/秒"), QStringLiteral("好道平均 %1 Hz").arg(g.valid_channels ? sum / g.valid_channels : 0, 0, 'f', 1), KpiTile::Tone::Good);
    int64_t eb = 0;
    const auto pop = state_->population(500, eb);
    QVector<float> trend;
    for (size_t i = 0; i + 10 <= pop.size(); i += 10) {
        float s = 0;
        for (size_t k = 0; k < 10; ++k) s += pop[i + k];
        trend.push_back(s);
    }
    rate_->set_trend(trend);
    active_->set(QString::number(active), QStringLiteral("/ %1 道").arg(g.valid_channels), QStringLiteral("最近 2 秒有过放电的好道"));
    units_->set(QString::number(g.units_good), QStringLiteral("个合格"), QStringLiteral("暂定 %1 · 全部 %2 · 不等于神经元数").arg(g.units_provisional).arg(g.units_total),
                g.units_good > 0 ? KpiTile::Tone::Good : KpiTile::Tone::Normal);
    noise_->set(g.valid_channels ? QString::number(g.global_noise, 'f', 1) : QStringLiteral("—"), QStringLiteral("µV"),
                QStringLiteral("RMS %1 µV · 单元信噪比 %2").arg(g.global_rms, 0, 'f', 1).arg(g.global_snr > 0 ? QString::number(g.global_snr, 'f', 1) : QStringLiteral("—")));
    QStringList bad;
    for (size_t i = 0; i < f.ch.size() && bad.size() < 4; ++i) if (f.ch[i].bad && i < names_.size()) bad << QString::fromStdString(names_[i]);
    const int seen = g.valid_channels + g.abnormal_channels;
    bad_->set(seen ? QString::number(g.abnormal_channels) : QStringLiteral("—"), QStringLiteral("/ %1 道").arg(g.total_channels),
              g.abnormal_channels ? bad.join(QStringLiteral("、")) + (g.abnormal_channels > bad.size() ? QStringLiteral(" 等") : QString())
                                  : seen < g.total_channels ? QStringLiteral("还有 %1 道没收到数据").arg(g.total_channels - seen) : QStringLiteral("没有发现坏道"),
              g.abnormal_channels ? KpiTile::Tone::Warn : KpiTile::Tone::Normal);
    health_->set(QString::number(dropped_), QStringLiteral("块"), dropped_ > 0 ? QStringLiteral("分选没跟上，录盘不受影响") : health_text_,
                 dropped_ > 0 ? KpiTile::Tone::Bad : KpiTile::Tone::Normal);

    // 活跃榜
    std::vector<int> order;
    for (int i = 0; i < static_cast<int>(f.ch.size()); ++i) if (!f.ch[i].bad && f.ch[i].rate >= kActiveHz) order.push_back(i);
    const size_t keep = std::min<size_t>(order.size(), list_->visible_rows());
    std::partial_sort(order.begin(), order.begin() + keep, order.end(), [&](int a, int b) {
        return f.ch[a].rate != f.ch[b].rate ? f.ch[a].rate > f.ch[b].rate : a < b;
    });
    constexpr int kTrend = 60;
    const auto hist = state_->rate_history(kTrend);
    std::vector<ActivityList::Row> rows;
    for (size_t i = 0; i < keep; ++i) {
        ActivityList::Row r;
        r.ch = order[i];
        r.name = QString::fromStdString(names_[r.ch]);
        r.rate = f.ch[r.ch].rate;
        r.units = f.ch[r.ch].units;
        if (hist.size() >= (r.ch + 1) * size_t(kTrend)) r.trend.assign(hist.begin() + r.ch * kTrend, hist.begin() + (r.ch + 1) * kTrend);
        rows.push_back(std::move(r));
    }
    list_->set_rows(std::move(rows));
}

void OverviewPanel::refresh() {
    if (state_->channel_names() != names_) rebuild_channels();
    scene_->set_frame(state_->live());
    raster_->refresh();
    scope_->set_data(state_->scope(channel_, 15000));
    // 写成数字的都等这一份换了再一起改，同一屏不会出现两个不同的发放率。
    const auto numbers = state_->numbers();
    if (numbers->version != shown_version_ || !mid_.isValid()) {
        shown_version_ = numbers->version;
        scene_->set_numbers(numbers);
        refresh_numbers(*numbers);
        const bool bad = state_->channel_bad(channel_);
        table_->set_units(state_->unit_summaries(channel_), bad);
        focus_->set_title(QStringLiteral("当前通道 %1").arg(QString::fromStdString(state_->channel_name(channel_))));
        const LiveChannel now = channel_ < static_cast<int>(numbers->live.ch.size()) ? numbers->live.ch[channel_] : LiveChannel{};
        focus_->set_note(bad ? QStringLiteral("坏道，不参与统计")
                             : now.measured ? QStringLiteral("%1 Hz · 噪声 %2 µV").arg(now.rate, 0, 'f', 1).arg(now.sigma, 0, 'f', 1) : QStringLiteral("还没有数据"));
    }
    if (!mid_.isValid() || mid_.elapsed() >= 160) {
        mid_.restart();
        overlay_->set_threshold(state_->channel_threshold(channel_, -50.0f));
        overlay_->set_waves(state_->channel_all_unit_waveforms(channel_, 20), state_->raw_time(), state_->sample_rate());
        feature_->set_waves(state_->channel_detail(channel_, 400));
    }
}

}  // namespace app
