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
    ~SpikeSortModule() override;  // 定义放 .cpp：头文件里成员类型不完整，否则 Mac/Linux 编不过
    // 由 ControlWindow::createMenus() 调用。attach 起读线程（缓冲里固定有分选这一路读者，没人读就会堵住采集），
    // menuAction 返回 “Spike Sort” 菜单项。
    static void attach(ControllerInterface* ci, SystemState* state, QWidget* parent);
    static QAction* menuAction();
    // 仅在销毁控制器前调用。停止采集或单独关闭分选窗口时仍需排空 FIFO。
    static void shutdown(ControllerInterface* ci);

    // 仅在释放控制器前调用：先停读线程、销毁分选窗口，再让 RHX 释放波形缓冲。
    static void shutdown(ControllerInterface* ci);

    void showWindow();
    void stopThreads();  // 程序退出前停掉读线程；必须早于 RHX 释放波形缓冲

    std::shared_ptr<app::StateStore> stateStore() const { return state_; }
    SorterDataThread* dataThread() const { return thread_.get(); }

private:
    explicit SpikeSortModule(QObject* parent = nullptr);
    void ensureThread();

    static SpikeSortModule* inst_;
    ControllerInterface* ci_ = nullptr;
    SystemState* sysState_ = nullptr;
    QWidget* parentWidget_ = nullptr;
    std::shared_ptr<app::StateStore> state_;
    std::unique_ptr<SorterDataThread> thread_;
    QPointer<SorterModuleWindow> window_;  // Qt parent = parentWidget_，随主窗口释放后自动置空
};

}  // namespace spikesort

#endif  // SPIKESORT_SPIKE_SORT_MODULE_H
