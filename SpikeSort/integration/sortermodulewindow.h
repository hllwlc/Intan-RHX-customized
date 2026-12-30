// Spike Sort 主窗口：左侧导航 + 顶栏（来源、采集 / 录音状态、当前通道、冻结与导出）+ 可收起的设置 + 九个页面。
// 数据来自 RHX 内嵌 FIFO，打开即开始分选；关闭停止分选，但读线程继续排空缓冲。
#ifndef SPIKESORT_SORTERMODULEWINDOW_H
#define SPIKESORT_SORTERMODULEWINDOW_H

#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointer>
#include <QStringList>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "sorter/online_sorter.h"
#include "state_store.h"
#include "worker.h"

class QButtonGroup;
class QCheckBox;
class QCloseEvent;
class QComboBox;
class QCompleter;
class QDoubleSpinBox;
class QFileDialog;
class QFrame;
class QLabel;
class QLineEdit;
class QMessageBox;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QStringListModel;
class QTimer;
class QToolButton;
class SystemState;

namespace app {
class MapPanel;
class MultiChannelPanel;
class OverviewPanel;
class RasterPanel;
class ResponsePanel;
class RowViewPanel;
class SingleChannelPanel;
class SpectrumPanel;
class StatusLamp;
class UnitPanel;
}

namespace spikesort {

class SorterDataThread;

class SorterModuleWindow : public QMainWindow {
    Q_OBJECT
public:
    enum Page { Overview, Multi, Rows, Single, Raster, Map, Units, Response, Spectrum, PageCount };

    SorterModuleWindow(std::shared_ptr<app::StateStore> state, SorterDataThread* thread,
                       SystemState* rhx, QWidget* parent = nullptr);
    ~SorterModuleWindow() override;
    // RHX 自己的缓冲用了百分之几；满了它会自动停采
    void setBufferGauge(std::function<double()> percent) { buffer_percent_ = std::move(percent); }

    void startSorting();
    void stopSorting();
    void onRecordingTriggered(qint64 rhxTimestamp, const QString& fileStamp, bool newSegment);
    void onDiskSpace(double gigabytes, double minutes);
    void onControllerStopped();
    void onSaveError(const QString& html);  // RHX 会弹自己的框，这里在本窗口也留一条，全屏时不会漏看

protected:
    void resizeEvent(QResizeEvent* e) override;
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onTick();
    void onClear();
    void onAutoRecord();
    void onLogToggled();

private:
    void setupUi();
    QWidget* buildTopBar();
    QWidget* buildSettings();
    QWidget* buildNav();
    void buildShortcuts();

    // 设置
    void applySettings();
    void loadSettings();
    void saveSettings();
    void onThresholdEdited();
    void onSorterEdited();
    void onThresholdDragged(float uv);
    void updateSettingControls();
    void updateBurstPreview();

    // 页面与当前通道
    void showPage(int page);
    void selectChannel(int ch);          // 所有页面一起切到这个通道
    void openChannel(int ch);            // 选中并打开单通道页
    void stepChannel(int delta);
    void findChannel(const QString& text);
    void toggleStar();
    void loadStars();
    void applyMonitor();                 // 监听跟着当前通道走
    void refreshPage();
    std::shared_ptr<app::StateStore> view() const { return frozen_ ? frozen_ : state_; }
    void setFrozen(bool on);
    void showStore(const std::shared_ptr<app::StateStore>& v);  // 所有页面一起换数据来源
    void setDemo(bool on);
    void syncLayout();                   // 头台重新扫描后刷新通道
    void readImpedance();

    // 采集、录音
    void control(const char* slot);      // 调 RHX 主窗口的同名槽，排队执行
    QString autoRecordProblem() const;   // 现在为什么不能开自动录；空串表示可以
    void finishAutoRecord(const QString& note);
    void updateRecordState();
    void updateStatus();

    // 输出
    void notify(const QString& title, const QString& text);  // 不阻塞的提示框
    enum class Topic { Other, Frozen, PickFile, Behind, Threshold, Search, Buffer };
    void placeNotice();
    void dropNotice(Topic topic);  // 那件事已经过去了，收起对应的提示
    void say(const QString& text, bool warn = false, int seconds = 0, Topic topic = Topic::Other);        // 顶栏下方的提示条，几秒后自己收起
    void startLog(const QString& path);
    static QStringList logFiles(const QString& path);
    QString outputFolder() const;
    void saveScreenshot();
    void saveReport();
    std::vector<std::pair<QString, QString>> currentSettings() const;
    QString sourceName() const;

    std::shared_ptr<app::StateStore> state_;
    std::shared_ptr<app::StateStore> frozen_;
    std::vector<std::pair<QString, QString>> frozen_settings_;  // 冻结那一刻的设置，小结用
    uint64_t shown_version_ = 0;
    Topic topic_ = Topic::Other;
    SorterDataThread* thread_;
    SystemState* rhx_;
    int layout_version_ = -1;
    std::unique_ptr<app::Worker> worker_;

    // 顶栏
    QLabel *title_label_, *source_label_;
    app::StatusLamp* lamp_;
    QPushButton *run_btn_, *rec_btn_, *record_btn_;
    QLineEdit* search_;
    QCompleter* completer_;
    QStringListModel* names_model_;
    QToolButton *star_btn_, *listen_btn_, *freeze_btn_, *settings_btn_, *demo_btn_;
    QPushButton* log_btn_;
    QFrame* notice_;
    QLabel* notice_text_;
    QTimer* notice_timer_;
    QWidget *nav_, *settings_;

    // 设置
    QComboBox *threshold_mode_combo_, *sorter_combo_;
    QDoubleSpinBox *multiplier_spin_, *threshold_spin_;
    QLabel* max_clusters_label_;
    QSpinBox* max_clusters_spin_;
    QCheckBox* artifact_reject_check_;
    QPushButton* clear_btn_;
    QSpinBox *trig_channels_, *trig_spikes_, *pre_spin_, *post_spin_;
    QLabel* record_label_;
    QLineEdit* name_edit_;

    // 页面
    QStackedWidget* pages_;
    QButtonGroup* nav_group_;
    app::OverviewPanel* overview_;
    app::MultiChannelPanel* multi_;
    app::RowViewPanel* row_view_;
    app::SingleChannelPanel* single_;
    app::RasterPanel* raster_;
    app::MapPanel* map_;
    app::UnitPanel* unit_;
    app::ResponsePanel* response_;
    app::SpectrumPanel* spectrum_;
    int channel_ = 0;
    QStringList stars_;                  // 按通道原生名存

    // 录音与导出状态
    QString log_path_;
    QStringList closing_files_;  // 上一份导出还在后台写的文件
    std::function<double()> buffer_percent_;
    bool waiting_ = false;               // 已请求放电自动录，到 RHX 停止采集为止
    bool saw_running_ = false;
    bool resume_run_ = false;            // 停掉自动录之后接着普通采集
    bool arm_when_stopped_ = false;      // 正在采集时点了自动录：先停下来再进入等待
    bool close_confirmed_ = false;
    int trigger_count_ = 0;
    QStringList trigger_rows_;           // 每个自动录音文件的时间零点，停止导出时写成旁表
    QPointer<QFileDialog> file_dialog_;
    QPointer<QMessageBox> close_box_;
    bool was_running_ = false, was_recording_ = false;
    QElapsedTimer run_clock_, rec_clock_;
    double disk_gb_ = -1, disk_min_ = -1;
    bool disk_warned_ = false;
    bool demo_was_fullscreen_ = false, demo_ = false;

    // 状态栏
    QLabel *coverage_label_, *config_label_, *filter_label_, *latency_label_, *dropped_label_, *artifact_label_, *fps_label_;

    QTimer* timer_;
    int fps_frames_ = 0;
    double fps_ = 0;
    QElapsedTimer fps_timer_;
    sorter::ClusterMethod method_ = sorter::ClusterMethod::Gmm;
};

}  // namespace spikesort

#endif  // SPIKESORT_SORTERMODULEWINDOW_H
