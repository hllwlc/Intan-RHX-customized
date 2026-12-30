// Spike Sort 工具窗口：控制栏 + 五标签页 + 状态栏。数据来自 RHX 内嵌 FIFO，
// 打开即自动开始分选（无需 TCP 连接）；关闭停止分选但读线程继续 dummy-drain。
#ifndef SPIKESORT_SORTERMODULEWINDOW_H
#define SPIKESORT_SORTERMODULEWINDOW_H

#include <QMainWindow>
#include <QElapsedTimer>
#include <QPointer>
#include <QStringList>

#include <memory>

#include "state_store.h"
#include "worker.h"
#include "sorter/online_sorter.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTimer;
class QCloseEvent;
class QFileDialog;
class QMessageBox;
class SystemState;

namespace app {
class MultiChannelPanel;
class RowViewPanel;
class SingleChannelPanel;
class RasterPanel;
class MapPanel;
}

namespace spikesort {

class SorterDataThread;

class SorterModuleWindow : public QMainWindow {
    Q_OBJECT
public:
    SorterModuleWindow(std::shared_ptr<app::StateStore> state, SorterDataThread* thread,
                       SystemState* rhx, QWidget* parent = nullptr);
    ~SorterModuleWindow() override;

    void startSorting();
    void onRecordingTriggered(qint64 rhxTimestamp, const QString& fileStamp, bool newSegment);
    void stopSorting();

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onTick();
    void onClear();
    void onThresholdModeChanged(int index);
    void onMultiplierChanged(double v);
    void onThresholdChanged(double v);
    void onSorterChanged(int index);
    void onMaxClustersChanged(int v);
    void onArtifactToggled(bool on);
    void onAutoRecord();
    void onLogToggled();

private:
    void setupUi();
    void applySettings();
    void loadSettings();
    void saveSettings();
    void updateAlgorithmControls();
    void notify(const QString& title, const QString& text);  // 不阻塞的提示框
    void startLog(const QString& path);
    void openChannel(int ch);        // 从总览/点阵/电极图跳到单通道页
    void syncLayout();               // 头台重新扫描后刷新通道
    void finishAutoRecord(const QString& note);
    void updateRecordState();
    void updateStatus();
    bool saveUnitTable(const QString& path);

    std::shared_ptr<app::StateStore> state_;
    SorterDataThread* thread_;
    SystemState* rhx_;
    int layout_version_ = -1;
    std::unique_ptr<app::Worker> worker_;

    QComboBox* threshold_mode_combo_;
    QDoubleSpinBox* multiplier_spin_;
    QDoubleSpinBox* threshold_spin_;
    QComboBox* sorter_combo_;
    QLabel* max_clusters_label_;
    QSpinBox* max_clusters_spin_;
    QCheckBox* artifact_reject_check_;
    QPushButton* clear_btn_;
    QPushButton* record_btn_;
    QPushButton* log_btn_;
    QSpinBox* trig_channels_;
    QSpinBox* trig_spikes_;
    QSpinBox* pre_spin_;
    QSpinBox* post_spin_;
    QLabel* record_label_;
    QString log_path_;
    bool waiting_ = false;    // 已请求放电自动录，到 RHX 停止采集为止
    bool saw_running_ = false;
    bool close_confirmed_ = false;
    int trigger_count_ = 0;
    QStringList trigger_rows_;  // 每个自动录音文件的时间零点，停止导出时写成旁表
    QPointer<QFileDialog> file_dialog_;
    QPointer<QMessageBox> close_box_;

    QTabWidget* tabs_;
    app::MultiChannelPanel* multi_;
    app::RowViewPanel* row_view_;
    app::SingleChannelPanel* single_;
    app::RasterPanel* raster_;
    app::MapPanel* map_;

    QLabel* coverage_label_;
    QLabel* filter_label_;
    QLabel* fps_label_;
    QLabel* latency_label_;
    QLabel* dropped_label_;
    QLabel* artifact_label_;
    QLabel* active_ch_label_;

    QTimer* timer_;
    int fps_frames_ = 0;
    QElapsedTimer fps_timer_;
    sorter::ClusterMethod method_ = sorter::ClusterMethod::Gmm;
};

}  // namespace spikesort

#endif  // SPIKESORT_SORTERMODULEWINDOW_H
