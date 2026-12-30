// 三维电极阵列：每个触点一根光柱，柱高 = 最近 2 秒发放率，刚放电时闪一下。拖动旋转、滚轮缩放、
// 单击选通道、双击进单通道页。全部用 QPainter 画，不要求显卡。
#ifndef APP_ARRAY_SCENE_H
#define APP_ARRAY_SCENE_H

#include <QElapsedTimer>
#include <QPixmap>
#include <QPointF>
#include <QWidget>
#include <array>
#include <memory>
#include <string>
#include <vector>

#include "channel_map.h"
#include "state_store.h"

namespace app {

class ArrayScene : public QWidget {
    Q_OBJECT
public:
    explicit ArrayScene(QWidget* parent = nullptr);

    // 触点位置：有构型表用真实坐标，没有就每个端口一块板，并在画面上写明。
    void set_channels(const std::vector<std::string>& names, const ChannelMap& map);
    void set_frame(const LiveFrame& frame);
    void set_numbers(std::shared_ptr<const Numbers> n) { numbers_ = std::move(n); }
    void set_selected(int ch) { selected_ = ch; update(); }
    void set_orbit(bool on) { orbit_ = on; clock_.restart(); }
    bool orbit() const { return orbit_; }
    void reset_view();
    void set_top_view() { yaw_ = 0; pitch_ = 1.5f; update(); }

    float yaw() const { return yaw_; }
    int site_at(const QPointF& pos) const;
    QPointF site_position(int ch) const;  // 触点底座在屏幕上的位置；不在图里返回 (-1,-1)

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

protected:
    void draw_depth_scale(QPainter& p, float gx, float gz);
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct Site {
        int ch = 0;
        float x = 0, z = 0;      // 归一化平面坐标
        float y = 0;             // 离底面的高度；只有给了深度的构型表才不为 0
        QString name;
        float height = 0;        // 当前显示高度（平滑过渡）
        float pulse = 0;         // 放电闪光，0–1
        int64_t last_t = -1, last_unit_t = -1;
        QPointF base, top;       // 上一次绘制的屏幕位置
        float scale = 1;
    };
    struct Projected { QPointF at; float depth; float scale; };
    Projected project(float x, float y, float z) const;
    void update_fit(float dt);   // 按当前视角把阵列放到画面正中、撑满；dt<0 表示立即到位
    void prepare_sprites();

    std::vector<Site> sites_;
    struct Board { QString name; QRectF area; };
    std::vector<Board> boards_;  // 没有构型表时，每个端口一块
    std::vector<std::string> shank_names_;  // 与 shanks_ 同序；构型表没写丝号时为空
    double depth0_ = 0, depth1_ = 0;        // 最浅、最深（µm）
    std::vector<std::vector<int>> shanks_;  // 立体构型：每根丝上的触点（sites_ 下标），由浅到深
    bool deep_ = false;
    float depth_y_ = 0;          // 立体构型的总高（归一化）
    LiveFrame frame_;
    std::shared_ptr<const Numbers> numbers_;  // 标签上的数字从这里取，和其他面板一致
    bool real_ = false;
    int missing_ = 0;            // 构型表里没有的通道数
    double um_per_unit_ = 0;     // 归一化 1 单位对应多少 µm
    float spacing_ = 0.05f;      // 归一化的最近触点间距
    float half_x_ = 1, half_z_ = 1;
    float full_hz_ = 20;         // 满高对应的发放率

    float fit_ = 0.0f;           // 投影比例
    QPointF center_;             // 投影中心在屏幕上的位置
    float yaw_ = kYaw, pitch_ = kPitch, zoom_ = 1.0f;
    bool orbit_ = false;
    bool dragging_ = false;
    QPointF press_, last_;
    int hover_ = -1;
    int selected_ = -1;
    QElapsedTimer clock_;
    static constexpr float kYaw = -0.32f, kPitch = 0.66f;
    bool many() const { return sites_.size() > 256; }
    float home_pitch() const { return deep_ ? 0.34f : many() ? 0.98f : kPitch; }
    float full_height() const { return deep_ ? 0.0f : many() ? 0.26f : 0.62f; }  // 道数多时柱子压低，前排不挡后排
    static constexpr int kLevels = 16;
    std::array<QPixmap, kLevels> beam_, cap_, flash_;
};

}  // namespace app

#endif  // APP_ARRAY_SCENE_H
