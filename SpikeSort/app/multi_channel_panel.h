// Qt 多通道视图：左侧全通道统计 + 右侧分页波形网格（每页 32–1024 可切换，右下角翻页）。
#ifndef APP_MULTI_CHANNEL_PANEL_H
#define APP_MULTI_CHANNEL_PANEL_H

#include <QWidget>
#include <QPixmap>
#include <QImage>
#include <QElapsedTimer>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "state_store.h"

class QCheckBox;
class QButtonGroup;
class QPushButton;
class QLabel;
class QSplitter;

namespace app {

class ChannelGrid : public QWidget {
    Q_OBJECT
public:
    explicit ChannelGrid(QWidget* parent = nullptr);
    struct Tile { QImage image; int channel = 0; QString name; QString info; bool bad = false; bool port_start = false; };
    void set_selected(int ch) { selected_ = ch; update(); }
    void set_tiles(std::vector<Tile> tiles, int cols, int rows);
signals:
    void channelSelected(int ch);   // 单击
    void channelActivated(int ch);  // 双击某格
protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
private:
    int tile_at(const QPointF& pos) const;
    std::vector<Tile> tiles_;
    int cols_ = 8, rows_ = 8;
    int selected_ = -1;
};

class MultiChannelPanel : public QWidget {
    Q_OBJECT
public:
    explicit MultiChannelPanel(std::shared_ptr<StateStore> state, QWidget* parent = nullptr);
    ~MultiChannelPanel() override;
    void set_state(std::shared_ptr<StateStore> state);
    void set_channel(int ch);
    void refresh();

signals:
    void channelSelected(int ch);
    void channelActivated(int ch);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private slots:
    void prev_page();
    void next_page();

private:
    struct BgResult {
        std::vector<ChannelGrid::Tile> tiles;
        int cols = 8, rows = 8;
        int page = 0;
        int pages = 1;
        int start = 0;
        int end = 0;
        bool valid = false;
    };
    void bg_loop();
    BgResult compute_frame();
    void show_stats(const GlobalStats& s);
    void blit_result(BgResult& r);
    int total_pages() const;

    std::shared_ptr<StateStore> store();  // 后台线程也用，加锁取
    std::shared_ptr<StateStore> state_;
    ChannelGrid* grid_;
    QCheckBox* common_check_;
    QButtonGroup* size_group_;
    QPushButton* prev_btn_;
    QPushButton* next_btn_;
    QLabel* page_label_;
    std::map<std::string, QLabel*> stat_values_;
    std::map<std::string, QLabel*> stat_labels_;
    std::atomic<int> page_{0};
    std::atomic<int> page_size_{64};
    std::atomic<bool> visible_{false};
    std::atomic<bool> common_{false};   // 各格统一量程
    std::atomic<float> tile_w_{160.0f}, tile_h_{110.0f};  // 界面上每格的实际像素
    std::thread bg_thread_;
    std::mutex bg_mtx_;
    std::atomic<bool> bg_stop_{false};
    BgResult bg_result_;
    bool bg_has_new_ = false;
    QElapsedTimer blit_timer_;
};

}  // namespace app

#endif  // APP_MULTI_CHANNEL_PANEL_H
