// Spike Sort 工具窗口：控制栏 + 三标签页 + 状态栏。数据来自 RHX 内嵌 FIFO，
// 打开即自动开始分选（无需 TCP 连接）；关闭停止分选但读线程继续 dummy-drain。
#ifndef SPIKESORT_SORTERMODULEWINDOW_H
#define SPIKESORT_SORTERMODULEWINDOW_H

#include <QMainWindow>
#include <QElapsedTimer>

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

namespace app {
class MultiChannelPanel;
class RowViewPanel;
class SingleChannelPanel;
}

namespace spikesort {

class SorterDataThread;

class SorterModuleWindow : public QMainWindow {
    Q_OBJECT
public:
    SorterModuleWindow(std::shared_ptr<app::StateStore> state, SorterDataThread* thread,
                       QWidget* parent = nullptr);
    ~SorterModuleWindow() override;

    void startSorting();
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

private:
    void setupUi();
    void applySettings();
    void loadSettings();
    void saveSettings();
    void updateAlgorithmControls();

    std::shared_ptr<app::StateStore> state_;
    SorterDataThread* thread_;
    std::unique_ptr<app::Worker> worker_;

    QComboBox* threshold_mode_combo_;
    QDoubleSpinBox* multiplier_spin_;
    QDoubleSpinBox* threshold_spin_;
    QComboBox* sorter_combo_;
    QComboBox* mode_combo_;
    QLabel* max_clusters_label_;
    QSpinBox* max_clusters_spin_;
    QCheckBox* artifact_reject_check_;
    QPushButton* clear_btn_;

    QTabWidget* tabs_;
    app::MultiChannelPanel* multi_;
    app::RowViewPanel* row_view_;
    app::SingleChannelPanel* single_;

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
