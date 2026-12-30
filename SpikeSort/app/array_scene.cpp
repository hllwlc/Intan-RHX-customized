#include "array_scene.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "hud.h"
#include "theme.h"

namespace app {

namespace {
constexpr float kFlatPitch = 1.22f;     // 仰角超过这里柱子逐渐放平，俯视时只看圆点颜色
constexpr float kPulseTau = 0.16f;      // 闪光衰减时间常数（秒）
}

ArrayScene::ArrayScene(QWidget* parent) : QWidget(parent) {
    setMinimumSize(360, 120);
    setMouseTracking(true);
    setCursor(Qt::OpenHandCursor);
    prepare_sprites();
    clock_.start();
}

void ArrayScene::prepare_sprites() {
    for (int i = 0; i < kLevels; ++i) {
        // 最低一档也要看得见，所以从色带的 0.18 处开始。
        const QColor c = theme::heat_color(0.18f + 0.82f * i / (kLevels - 1));
        QPixmap b(6, 64);
        b.fill(Qt::transparent);
        QPainter p(&b);
        for (int x = 0; x < 6; ++x) {
            const float side = 1.0f - std::fabs(x - 2.5f) / 3.4f;
            for (int y = 0; y < 64; ++y) {
                QColor q = c;
                q.setAlphaF(std::clamp(side * (0.20f + 0.75f * (63 - y) / 63.0f), 0.0f, 1.0f));
                p.setPen(q);
                p.drawPoint(x, y);
            }
        }
        beam_[i] = b;
        cap_[i] = hud::glow(c, 18);
        flash_[i] = hud::glow(c.lighter(135), 40);
    }
}

void ArrayScene::set_top_view() { yaw_ = 0; pitch_ = 1.5f; zoom_ = 1.0f; update_fit(-1); update(); }
void ArrayScene::reset_view() { yaw_ = kYaw; pitch_ = home_pitch(); zoom_ = 1.0f; update_fit(-1); update(); }

void ArrayScene::set_channels(const std::vector<std::string>& names, const ChannelMap& map) {
    const auto shape = std::make_pair(deep_, many());
    sites_.clear();
    boards_.clear();
    shanks_.clear();
    shank_names_.clear();
    deep_ = map.deep();
    depth_y_ = 0;
    missing_ = 0;
    real_ = false;
    if (!map.empty())
        for (const auto& n : names) real_ = real_ || map.find(n) != nullptr;
    deep_ = deep_ && real_;
    std::vector<std::pair<double, double>> xy;
    std::vector<double> depth;
    std::map<std::string, std::vector<int>> wires;
    if (real_) {
        for (size_t i = 0; i < names.size(); ++i) {
            const ChannelPos* q = map.find(names[i]);
            if (!q) { ++missing_; continue; }
            Site s;
            s.ch = static_cast<int>(i);
            s.name = QString::fromStdString(names[i]);
            wires[q->shank.empty() ? std::to_string(q->x) + "," + std::to_string(q->y) : q->shank].push_back(static_cast<int>(sites_.size()));
            depth.push_back(q->z);
            sites_.push_back(s);
            xy.emplace_back(q->x, -q->y);  // 场景里 z 往远处是正，取负后俯视和「电极图」页朝向一致
        }
    } else {
        const PortLayout grid = port_layout(names);
        for (const auto& q : grid.boards) boards_.push_back({QString::fromStdString(q.name), QRectF(q.x, -q.y - q.h, q.w, q.h)});
        for (size_t i = 0; i < names.size(); ++i) {
            Site s;
            s.ch = static_cast<int>(i);
            s.name = QString::fromStdString(names[i]);
            sites_.push_back(s);
            xy.emplace_back(grid.pos[i].x, -grid.pos[i].y);
        }
    }
    if (sites_.empty()) { update(); return; }
    double x0 = 1e18, x1 = -1e18, y0 = 1e18, y1 = -1e18;
    for (const auto& q : xy) {
        x0 = std::min(x0, q.first); x1 = std::max(x1, q.first);
        y0 = std::min(y0, q.second); y1 = std::max(y1, q.second);
    }
    double d0 = 0, d1 = 0;
    if (deep_) { d0 = *std::min_element(depth.begin(), depth.end()); d1 = *std::max_element(depth.begin(), depth.end()); }
    depth0_ = d0;
    depth1_ = d1;
    const double unit = std::max({(x1 - x0) / 2, (y1 - y0) / 2, (d1 - d0) / 1.5, 1e-9});
    if (deep_) {
        depth_y_ = static_cast<float>((d1 - d0) / unit);
        for (auto& w : wires) {
            std::sort(w.second.begin(), w.second.end(), [&](int a, int b) { return depth[a] < depth[b]; });
            shanks_.push_back(w.second);
            shank_names_.push_back(map.find(names[sites_[w.second.front()].ch])->shank);
        }
        for (size_t i = 0; i < sites_.size(); ++i) sites_[i].y = static_cast<float>((d1 - depth[i]) / unit);
    }
    um_per_unit_ = real_ ? unit : 0;
    half_x_ = static_cast<float>((x1 - x0) / 2 / unit);
    half_z_ = static_cast<float>((y1 - y0) / 2 / unit);
    double nearest = 1e18;
    for (size_t i = 0; i < sites_.size(); ++i) {
        sites_[i].x = static_cast<float>((xy[i].first - (x0 + x1) / 2) / unit);
        sites_[i].z = static_cast<float>((xy[i].second - (y0 + y1) / 2) / unit);
        for (size_t j = i + 1; j < std::min(sites_.size(), i + 40); ++j) {
            const double flat = std::hypot(xy[i].first - xy[j].first, xy[i].second - xy[j].second);
            const double d = deep_ ? std::hypot(flat, depth[i] - depth[j]) : flat;
            if (d > 0) nearest = std::min(nearest, d);
        }
    }
    spacing_ = static_cast<float>(std::clamp(nearest / unit, 0.012, 0.25));
    for (auto& q : boards_)
        q.area = QRectF((q.area.left() - (x0 + x1) / 2) / unit, (q.area.top() - (y0 + y1) / 2) / unit, q.area.width() / unit, q.area.height() / unit);
    hover_ = -1;
    if (shape != std::make_pair(deep_, many())) { yaw_ = kYaw; pitch_ = home_pitch(); zoom_ = 1.0f; }  // 换了形态就回到合适的初始视角
    update_fit(-1);
    update();
}

void ArrayScene::set_frame(const LiveFrame& frame) {
    frame_ = frame;
    const float dt = std::min(0.2f, clock_.restart() / 1000.0f);
    if (orbit_ && !dragging_) yaw_ += dt * 0.12f;
    update_fit(dt);
    // 满高取好道里靠前的发放率，慢慢跟，柱子不会忽高忽低。
    std::vector<float> rates;
    for (const auto& s : sites_)
        if (s.ch < static_cast<int>(frame_.ch.size()) && !frame_.ch[s.ch].bad) rates.push_back(frame_.ch[s.ch].rate);
    float target = 20.0f;
    if (!rates.empty()) {
        const size_t k = static_cast<size_t>(0.98 * (rates.size() - 1));
        std::nth_element(rates.begin(), rates.begin() + k, rates.end());
        target = std::max(target, rates[k]);
    }
    full_hz_ += (target - full_hz_) * std::min(1.0f, dt * 1.5f);
    for (auto& s : sites_) {
        s.pulse *= std::exp(-dt / kPulseTau);
        if (s.ch >= static_cast<int>(frame_.ch.size())) continue;
        const auto& c = frame_.ch[s.ch];
        // 归到单元里的放电闪得亮；没归类的过阈只微微一闪，偶发干扰不抢眼
        if (c.last_unit_t >= 0 && c.last_unit_t != s.last_unit_t) s.pulse = 1.0f;
        else if (c.last_t >= 0 && c.last_t != s.last_t) s.pulse = std::max(s.pulse, 0.32f);
        s.last_t = c.last_t;
        s.last_unit_t = c.last_unit_t;
        const float h = c.bad ? 0.0f : std::min(1.0f, c.rate / full_hz_);  // 线性：柱高一半就是发放率一半，和色条刻度一致
        s.height += (h - s.height) * std::min(1.0f, dt * 7.0f);
    }
    update();
}

ArrayScene::Projected ArrayScene::project(float x, float y, float z) const {
    const float cy = std::cos(yaw_), sy = std::sin(yaw_), cp = std::cos(pitch_), sp = std::sin(pitch_);
    const float x1 = cy * x - sy * z, z1 = sy * x + cy * z;
    const float y1 = y * cp - z1 * -sp;       // 俯视：远处（z1 大）在画面上方
    const float depth = 3.4f + z1 * cp - y * sp;
    const float k = fit_ * zoom_ / depth;
    return {QPointF(center_.x() + x1 * k, center_.y() - y1 * k), depth, k};
}

void ArrayScene::update_fit(float dt) {
    // 用单位比例投影地面四角和满高四角，量出范围，再算要放大多少、往哪挪。
    const float z = zoom_, gx = half_x_ + 2.2f * spacing_, gz = half_z_ + 2.2f * spacing_;
    const float old_fit = fit_;
    const QPointF old_center = center_;
    fit_ = 1.0f;
    zoom_ = 1.0f;
    center_ = QPointF(0, 0);
    QRectF box;
    bool first = true;
    for (int sx : {-1, 1}) for (int sz : {-1, 1}) for (float y : {0.0f, std::max(full_height(), depth_y_)}) {
        const QPointF q = project(sx * gx, y, sz * gz).at;
        if (first) box = QRectF(q, QSizeF(0, 0));
        first = false;
        box.setLeft(std::min(box.left(), q.x())); box.setRight(std::max(box.right(), q.x()));
        box.setTop(std::min(box.top(), q.y())); box.setBottom(std::max(box.bottom(), q.y()));
    }
    zoom_ = z;
    const QRectF room(26, 34, std::max(50, width() - 52), std::max(50, height() - 34 - 38));
    const float want = static_cast<float>(std::min(room.width() / std::max(1e-6, box.width()), room.height() / std::max(1e-6, box.height())));
    const QPointF at = room.center() - box.center() * want * zoom_;
    const float t = dt < 0 || old_fit <= 0 ? 1.0f : std::min(1.0f, dt * 5.0f);  // 转动时慢慢跟，不一跳一跳
    fit_ = old_fit + (want - old_fit) * t;
    center_ = old_center + (at - old_center) * t;
}

void ArrayScene::resizeEvent(QResizeEvent*) { update_fit(-1); }

QPointF ArrayScene::site_position(int ch) const {
    for (const auto& s : sites_) if (s.ch == ch) return project(s.x, s.y, s.z).at;
    return {-1, -1};
}

int ArrayScene::site_at(const QPointF& pos) const {
    int best = -1;
    double dist = 18.0 * 18.0;
    for (int i = 0; i < static_cast<int>(sites_.size()); ++i) {
        // 到「底座—柱顶」这条线段的距离
        const QPointF a = sites_[i].base, b = sites_[i].top, ab = b - a, ap = pos - a;
        const double len = QPointF::dotProduct(ab, ab);
        const double t = len > 0 ? std::clamp(QPointF::dotProduct(ap, ab) / len, 0.0, 1.0) : 0.0;
        const QPointF d = pos - (a + t * ab);
        const double q = QPointF::dotProduct(d, d);
        if (q < dist) { dist = q; best = i; }
    }
    return best;
}

// 立体构型的丝号和深度尺。尺子立在画面最左边的那条棱上，转动时换棱，不会压到触点。
void ArrayScene::draw_depth_scale(QPainter& p, float gx, float gz) {
    p.setFont(theme::num_font(12));
    const QFontMetrics fm = p.fontMetrics();
    std::vector<QRectF> used;
    for (size_t i = 0; i < shanks_.size(); ++i) {
        if (shank_names_[i].empty() || shanks_[i].empty()) continue;
        const auto& s = sites_[shanks_[i][0]];
        const QPointF at = project(s.x, depth_y_ + 0.08f, s.z).at;
        const QString name = QStringLiteral("丝 ") + QString::fromStdString(shank_names_[i]);
        const QRectF box(at.x() - 30, at.y() - 19, 60, 15);
        bool clash = false;
        for (const auto& u : used) clash = clash || u.adjusted(8, 0, -8, 0).intersects(box.adjusted(8, 0, -8, 0));
        if (clash) continue;
        used.push_back(box);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(8, 20, 33, 170));
        p.drawRoundedRect(box.adjusted(10, 0, -10, 1), 3, 3);
        p.setPen(QColor("#c4e6ef"));
        p.drawText(box, Qt::AlignCenter, name);
    }
    if (depth1_ - depth0_ < 1) return;  // 不到 1 µm 等于同一深度，不画尺
    float ex = -gx, ez = -gz;
    for (float x : {-gx, gx}) for (float z : {-gz, gz}) if (project(x, 0, z).at.x() < project(ex, 0, ez).at.x()) { ex = x; ez = z; }
    p.setPen(QPen(QColor(150, 205, 220, 150), 1));
    p.drawLine(project(ex, 0, ez).at, project(ex, depth_y_, ez).at);
    const double raw = (depth1_ - depth0_) / 4, mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double step = raw / mag > 5 ? 10 * mag : raw / mag > 2 ? 5 * mag : raw / mag > 1 ? 2 * mag : mag;
    const double first = std::ceil(depth0_ / step) * step;
    for (int i = 0; i < 12; ++i) {
        const double d = first + i * step;
        if (d > depth1_ + 1e-3 * step) break;
        const QPointF at = project(ex, static_cast<float>((depth1_ - d) / um_per_unit_), ez).at;
        p.setPen(QPen(QColor(150, 205, 220, 190), 1));
        p.drawLine(at, at - QPointF(6, 0));
        p.setPen(QColor("#a9d6e2"));
        const QString t = QString::number(d, 'f', 0) + QStringLiteral(" µm");
        const double w = fm.horizontalAdvance(t);
        p.drawText(QPointF(std::max(4.0, at.x() - 10 - w), at.y() + 4), t);
    }
}

void ArrayScene::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QRectF full(rect());
    QRadialGradient bg(QPointF(width() / 2.0, height() * 0.55), std::max(width(), height()) * 0.7);
    bg.setColorAt(0, QColor("#10283a"));
    bg.setColorAt(0.6, QColor("#0a1826"));
    bg.setColorAt(1, QColor("#070f19"));
    p.fillRect(full, bg);
    if (sites_.empty()) {
        hud::placeholder(p, full, QStringLiteral("还没有放大器通道。请在 RHX 主窗口确认头台已接好，再重新扫描端口"));
        return;
    }
    p.setRenderHint(QPainter::Antialiasing);

    // 地面网格：每格一条线，越远越淡。
    const float gx = half_x_ + 2.2f * spacing_, gz = half_z_ + 2.2f * spacing_;
    const int nx = std::clamp(static_cast<int>(gx / 0.125f), 2, 10), nz = std::clamp(static_cast<int>(gz / 0.125f), 2, 10);
    for (int i = -nx; i <= nx; ++i) {
        const float x = gx * i / nx;
        QLinearGradient g(project(x, 0, -gz).at, project(x, 0, gz).at);
        g.setColorAt(0, QColor(90, 170, 190, std::abs(i) == nx ? 120 : 46));
        g.setColorAt(1, QColor(90, 170, 190, std::abs(i) == nx ? 90 : 20));
        p.setPen(QPen(g, 1));
        p.drawLine(project(x, 0, -gz).at, project(x, 0, gz).at);
    }
    for (int i = -nz; i <= nz; ++i) {
        const float z = gz * i / nz;
        p.setPen(QPen(QColor(90, 170, 190, std::abs(i) == nz ? 110 : 34), 1));
        p.drawLine(project(-gx, 0, z).at, project(gx, 0, z).at);
    }
    for (const auto& q : boards_) {  // 端口板：半透明底 + 边框，字母最后再写
        const float x0 = static_cast<float>(q.area.left()), x1 = static_cast<float>(q.area.right()), z0 = static_cast<float>(q.area.top()), z1 = static_cast<float>(q.area.bottom());
        const QPolygonF plate{project(x0, 0, z0).at, project(x1, 0, z0).at, project(x1, 0, z1).at, project(x0, 0, z1).at};
        p.setPen(QPen(QColor(110, 190, 205, 130), 1));
        p.setBrush(QColor(40, 110, 135, 34));
        p.drawPolygon(plate);
    }
    if (deep_) {  // 立体构型：上面一层是最浅的平面，每根丝从那里往下穿过自己的触点
        const float up = depth_y_ + 0.08f;
        const QPolygonF surface{project(-gx, up, -gz).at, project(gx, up, -gz).at, project(gx, up, gz).at, project(-gx, up, gz).at};
        p.setPen(QPen(QColor(110, 190, 205, 90), 1));
        p.setBrush(QColor(60, 150, 175, 20));
        p.drawPolygon(surface);
        for (const auto& w : shanks_) {
            if (w.empty()) continue;
            QPolygonF line{project(sites_[w[0]].x, up, sites_[w[0]].z).at};
            for (int i : w) line << project(sites_[i].x, sites_[i].y, sites_[i].z).at;
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(120, 190, 210, 60), 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPolyline(line);
            p.setPen(QPen(QColor(190, 228, 238, 130), 1.2));
            p.drawPolyline(line);
        }
    }

    // 由远到近画，近的盖住远的。
    std::vector<int> order(sites_.size());
    std::vector<float> depth(sites_.size());
    const float lift = full_height() * std::clamp(1.0f - (pitch_ - kFlatPitch) / 0.22f, 0.0f, 1.0f);
    for (size_t i = 0; i < sites_.size(); ++i) {
        const auto a = project(sites_[i].x, sites_[i].y, sites_[i].z);
        const auto b = project(sites_[i].x, sites_[i].y + lift * sites_[i].height, sites_[i].z);
        sites_[i].base = a.at;
        sites_[i].top = b.at;
        sites_[i].scale = a.scale;
        order[i] = static_cast<int>(i);
        depth[i] = a.depth;
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) { return depth[a] > depth[b]; });
    const double squash = deep_ ? 1.0 : std::clamp(static_cast<double>(std::sin(pitch_)), 0.25, 1.0);
    const bool crowd = many();
    for (int i : order) {
        const Site& s = sites_[i];
        const bool known = s.ch < static_cast<int>(frame_.ch.size());
        const bool bad = known && frame_.ch[s.ch].bad;
        const double r = std::clamp(0.30 * spacing_ * s.scale, 1.6, 15.0);
        if (bad) {  // 坏道：灰色空心加斜线，不起柱
            p.setPen(QPen(QColor("#7f8f9d"), 1));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(s.base, r, r * squash);
            p.drawLine(s.base + QPointF(-r, -r * squash), s.base + QPointF(r, r * squash));
            continue;
        }
        const int level = std::clamp(static_cast<int>(s.height * (kLevels - 1) + 0.5f), 0, kLevels - 1);
        const QColor c = theme::heat_color(0.18f + 0.82f * level / (kLevels - 1));
        QColor pad = c;
        pad.setAlpha(known && frame_.ch[s.ch].measured ? 120 : 45);
        p.setPen(crowd ? Qt::NoPen : QPen(c, 1));
        p.setBrush(pad);
        p.drawEllipse(s.base, r, r * squash);
        if (s.pulse > 0.04f && !crowd) {  // 地面上一圈短促的亮环，只表示「刚放过电」
            QColor ring = c.lighter(130);
            ring.setAlphaF(0.75f * s.pulse);
            const double k = 1.0 + 1.5 * (1.0 - s.pulse);
            p.setPen(QPen(ring, 1.4));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(s.base, r * k * 1.25, r * k * squash * 1.25);
        }
        const double h = s.base.y() - s.top.y();
        if (h > 1.5) {
            const double w = std::clamp(r * 1.05, 2.0, 13.0);
            p.drawPixmap(QRectF(s.top.x() - w / 2, s.top.y(), w, h), beam_[level], QRectF(beam_[level].rect()));
        }
        const double g = std::clamp(r * (deep_ ? 1.6 + 1.6 * s.height : 1.9), 3.0, crowd ? 8.0 : 24.0);
        p.drawPixmap(QRectF(s.top.x() - g, s.top.y() - g, 2 * g, 2 * g), cap_[level], QRectF(cap_[level].rect()));
        if (s.pulse > 0.05f) {
            const double f = std::min(g * (1.35 + 0.9 * s.pulse), crowd ? 10.0 : 60.0);
            p.setOpacity(s.pulse);
            p.drawPixmap(QRectF(s.top.x() - f, s.top.y() - f, 2 * f, 2 * f), flash_[level], QRectF(flash_[level].rect()));
            p.setOpacity(1.0);
        }
    }

    if (deep_) draw_depth_scale(p, gx, gz);
    for (const auto& q : boards_) {  // 端口字母写在板的前沿外侧，垫一小块底色，不会被柱子埋掉
        const auto at = project(static_cast<float>(q.area.left()), 0, static_cast<float>(q.area.top()));
        const int px = std::clamp(static_cast<int>(0.07f * at.scale), 13, 22);
        p.setFont(theme::num_font(px));
        const double tw = p.fontMetrics().horizontalAdvance(q.name) + 8;
        const QRectF box(at.at.x() - tw - 2, at.at.y() - 2, tw, px + 5);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(8, 20, 33, 200));
        p.drawRoundedRect(box, 3, 3);
        p.setPen(QColor("#c4e6ef"));
        p.drawText(box, Qt::AlignCenter, q.name);
    }

    // 标注：选中通道一定标；另标最活跃的几道，和已有标签重叠的就不标。
    std::vector<QRectF> used;
    auto tag = [&](const Site& s, const QColor& c, bool strong) {
        const auto& f = numbers_ && s.ch < static_cast<int>(numbers_->live.ch.size()) ? numbers_->live.ch[s.ch] : frame_.ch[s.ch];
        const QString a = s.name, b = QStringLiteral("%1 Hz · %2 单元").arg(f.rate, 0, 'f', 1).arg(f.units);
        const QFont big = theme::num_font(strong ? 15 : 12), small = theme::font(11);
        const double w = strong ? std::max(QFontMetricsF(big).horizontalAdvance(a), QFontMetricsF(small).horizontalAdvance(b)) + 18
                                : QFontMetricsF(big).horizontalAdvance(a) + 12;
        const double h = strong ? 38 : 18;
        QPointF at = s.top + QPointF(strong ? 26 : 12, strong ? -52 : -26);
        if (strong && deep_) {  // 立体构型的触点前后成串，信息框放到整串右边，用线连过去
            for (const auto& q : sites_) at.setX(std::max(at.x(), q.top.x() + 34));
            at.setY(s.top.y() - h);
        }
        at.setX(std::clamp(at.x(), 6.0, width() - w - 6.0));
        at.setY(std::clamp(at.y(), 30.0, height() - h - 30.0));
        const QRectF box(at, QSizeF(w, h));
        for (const auto& u : used) if (!strong && u.adjusted(-3, -3, 3, 3).intersects(box)) return;
        used.push_back(box);
        p.setPen(QPen(c, strong ? 1.3 : 0.8));
        p.setBrush(Qt::NoBrush);
        p.drawLine(s.top, at + QPointF(0, h));
        p.setBrush(QColor(8, 20, 33, strong ? 225 : 175));
        p.drawRoundedRect(QRectF(at, QSizeF(w, h)), 3, 3);
        p.setPen(strong ? QColor("#f4fbff") : QColor("#cfe0ee"));
        p.setFont(big);
        p.drawText(QRectF(at + QPointF(strong ? 9 : 6, strong ? 3 : 0), QSizeF(w, strong ? 18 : h)), Qt::AlignLeft | Qt::AlignVCenter, a);
        if (strong) {
            p.setFont(small);
            p.setPen(QColor("#b4c8d9"));
            p.drawText(QRectF(at + QPointF(9, 20), QSizeF(w, 15)), Qt::AlignLeft | Qt::AlignVCenter, b);
        }
    };
    std::vector<int> top;
    for (int i : order) {
        const auto& s = sites_[i];
        if (s.ch < static_cast<int>(frame_.ch.size()) && !frame_.ch[s.ch].bad && frame_.ch[s.ch].rate > 0.5f && s.ch != selected_) top.push_back(i);
    }
    const size_t keep = std::min<size_t>(5, top.size());
    std::partial_sort(top.begin(), top.begin() + keep, top.end(), [&](int a, int b) {
        const float ra = frame_.ch[sites_[a].ch].rate, rb = frame_.ch[sites_[b].ch].rate;
        return ra != rb ? ra > rb : sites_[a].ch < sites_[b].ch;
    });
    for (const auto& s : sites_) {
        if (s.ch != selected_ || s.ch >= static_cast<int>(frame_.ch.size())) continue;
        const double r = std::clamp(0.30 * spacing_ * s.scale, 1.6, 15.0) + 6;
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(theme::ACCENT_PRIMARY), 2));
        for (int q = 0; q < 4; ++q) p.drawArc(QRectF(s.base.x() - r, s.base.y() - r * squash, 2 * r, 2 * r * squash), (q * 90 + 20) * 16, 50 * 16);
        tag(s, QColor(theme::ACCENT_PRIMARY), true);
    }

    for (size_t k = 0; k < keep; ++k) tag(sites_[top[k]], QColor(255, 226, 122, 170), false);

    // 图例与说明：柱高、颜色代表什么，位置是不是真实坐标。
    p.setFont(theme::font(11));
    p.setPen(QColor("#a9bfd2"));
    p.drawText(QRectF(12, height() - 24, width() - 24, 16), Qt::AlignLeft | Qt::AlignVCenter,
               !deep_ && lift <= 0 ? (width() < 620 ? QStringLiteral("颜色 = 2 秒发放率") : QStringLiteral("颜色 = 最近 2 秒发放率　闪光 = 刚放过电　灰色斜线 = 坏道"))
               : width() < 620 ? (deep_ ? QStringLiteral("大小和颜色 = 2 秒发放率") : QStringLiteral("柱高和颜色 = 2 秒发放率"))
                             : (deep_ ? QStringLiteral("亮点大小和颜色 = 最近 2 秒发放率　闪光 = 刚放过电　灰色斜线 = 坏道")
                                      : QStringLiteral("柱高和颜色 = 最近 2 秒发放率　闪光 = 刚放过电　灰色斜线 = 坏道")));
    const QRectF bar(width() - 176, height() - 21, 96, 8);
    for (int i = 0; i < 96; ++i) p.fillRect(QRectF(bar.left() + i, bar.top(), 1.2, bar.height()), theme::heat_color(0.18f + 0.82f * i / 95.0f));
    p.drawText(QRectF(bar.left() - 24, bar.top() - 5, 20, 18), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("0"));
    p.drawText(QRectF(bar.right() + 6, bar.top() - 5, 74, 18), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("≥ %1 Hz").arg(full_hz_, 0, 'f', 0));
    QString where = real_ ? (deep_ ? QStringLiteral("按构型表的立体结构，细线是每根丝，上面一层是最浅处") : QStringLiteral("按构型表的真实坐标")) + (missing_ > 0 ? QStringLiteral("，另有 %1 道不在表里、没有画").arg(missing_) : QString())
                          : QStringLiteral("没有构型表：按端口和编号排列，不代表真实位置");
    p.setPen(real_ ? QColor("#a9bfd2") : QColor(theme::ACCENT_AMBER));
    p.drawText(QRectF(12, 8, width() - 24, 16), Qt::AlignLeft | Qt::AlignVCenter, where);
    if (real_ && um_per_unit_ > 0) {
        const double um = std::pow(10.0, std::floor(std::log10(std::max(1.0, um_per_unit_ * 2 * half_x_))));
        const auto a = project(-gx, 0, -gz), b = project(-gx + static_cast<float>(um / um_per_unit_), 0, -gz);
        p.setPen(QPen(QColor("#eaf4fd"), 2));
        p.drawLine(a.at, b.at);
        p.drawText(QRectF(a.at.x() - 10, a.at.y() + 4, 120, 16), Qt::AlignLeft, QStringLiteral("%1 µm").arg(um));
    }
}

void ArrayScene::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    press_ = last_ = e->position();
    dragging_ = true;
    setCursor(Qt::ClosedHandCursor);
}

void ArrayScene::mouseMoveEvent(QMouseEvent* e) {
    if (dragging_) {
        const QPointF d = e->position() - last_;
        last_ = e->position();
        if ((e->position() - press_).manhattanLength() < 4) return;
        yaw_ += static_cast<float>(d.x()) * 0.008f;
        pitch_ = std::clamp(pitch_ + static_cast<float>(d.y()) * 0.006f, 0.22f, 1.5f);
        update();
        return;
    }
    const int i = site_at(e->position());
    if (i == hover_) return;
    hover_ = i;
    if (i < 0 || sites_[i].ch >= static_cast<int>(frame_.ch.size())) { QToolTip::hideText(); return; }
    const auto& c = frame_.ch[sites_[i].ch];
    QToolTip::showText(e->globalPosition().toPoint(),
                       QStringLiteral("%1 · %2 Hz · %3 个单元 · 噪声 %4 µV%5\n单击选中，双击看单通道")
                           .arg(sites_[i].name).arg(c.rate, 0, 'f', 1).arg(c.units).arg(c.sigma, 0, 'f', 1)
                           .arg(c.bad ? QStringLiteral(" · 坏道") : QString()), this);
}

void ArrayScene::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    dragging_ = false;
    setCursor(Qt::OpenHandCursor);
    if ((e->position() - press_).manhattanLength() >= 4) return;
    const int i = site_at(e->position());
    if (i >= 0) emit channelSelected(sites_[i].ch);
}

void ArrayScene::mouseDoubleClickEvent(QMouseEvent* e) {
    const int i = site_at(e->position());
    if (i >= 0) emit channelActivated(sites_[i].ch);
    else reset_view();
}

void ArrayScene::wheelEvent(QWheelEvent* e) {
    zoom_ = std::clamp(zoom_ * std::exp(e->angleDelta().y() / 900.0f), 0.5f, 4.0f);
    e->accept();
    update();
}

void ArrayScene::leaveEvent(QEvent*) { hover_ = -1; }

}  // namespace app
