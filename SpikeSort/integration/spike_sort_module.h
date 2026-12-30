// Spike Sort 模块单例：菜单入口 + 常驻读线程 + 状态仓 + 工具窗口。
// menuAction() 在 ControlWindow::createMenus() 内调用：既加菜单项，又启动常驻
// dummy-drain 读线程（早于任何采集，规避 ReaderSorter 钉住 FIFO 的 45s 陷阱）。
#ifndef SPIKESORT_SPIKE_SORT_MODULE_H
#define SPIKESORT_SPIKE_SORT_MODULE_H

#include <QObject>
#include <QPointer>

#include <memory>

class QAction;
class QWidget;
class ControllerInterface;
class SystemState;

namespace app { class StateStore; }

namespace spikesort {

class SorterDataThread;
class SorterModuleWindow;

class SpikeSortModule : public QObject {
    Q_OBJECT
public:
    static SpikeSortModule* instance();
    // 由 ControlWindow::createMenus() 调用，返回 “Spike Sort” 菜单项。
    static QAction* menuAction(ControllerInterface* ci, SystemState* state, QWidget* parent);
    // 仅在销毁控制器前调用。停止采集或单独关闭分选窗口时仍需排空 FIFO。
    static void shutdown(ControllerInterface* ci);

    void showWindow();

    std::shared_ptr<app::StateStore> stateStore() const { return state_; }
    SorterDataThread* dataThread() const { return thread_.get(); }

private:
    explicit SpikeSortModule(QObject* parent = nullptr);
    ~SpikeSortModule() override;
    void ensureThread();

    static SpikeSortModule* inst_;
    ControllerInterface* ci_ = nullptr;
    SystemState* sysState_ = nullptr;
    QWidget* parentWidget_ = nullptr;
    std::shared_ptr<app::StateStore> state_;
    std::unique_ptr<SorterDataThread> thread_;
    QPointer<SorterModuleWindow> window_;  // 主窗口可能已经销毁了这个子窗口
};

}  // namespace spikesort

#endif  // SPIKESORT_SPIKE_SORT_MODULE_H
