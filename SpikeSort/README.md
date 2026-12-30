# SpikeSort — RHX 内嵌实时分选模块

把 C++/Qt6 实时 Spike 分选软件作为**自包含文件夹**集成进 Intan RHX。日常分选迭代只改本文件夹；
下文列出 RHX 与分选模块的接入点。

- 菜单入口：**Tools → Spike Sort**
- 数据通路：直读 RHX 内部 `WaveformFifo` 的 GPU HIGH 频段，**不走 TCP**，无 socket 背压。
- 基线：Intan RHX 3.5.2 + 45 s 修复（`customized` 分支）。

## 1. 目录结构

```
SpikeSort/
├── spike_sort.pri          qmake 子工程清单（$$PWD 相对，自包含）
├── core/                   vendored 分选核心（无 Qt 依赖）
│   ├── include/sorter/     types/detector/rolling_model/model_fit/online_sorter/thread_pool
│   ├── src/                detector/rolling_model/model_fit/online_sorter
│   └── third_party/eigen/  header-only（勿改）
├── app/                    与独立程序共享的 Qt 层
│   ├── block_source.h      抽象波形块数据源接口
│   ├── worker.{h,cpp}      统一分选循环（检波+异步拟合+状态仓），与数据源解耦
│   ├── state_store.{h,cpp} 线程安全状态仓
│   ├── row_view_panel.*    逐通道视图
│   ├── single_channel_panel.*  单通道视图
│   ├── multi_channel_panel.*   多通道视图
│   └── theme.h             浅色样式
├── integration/            RHX 专属胶水
│   ├── sorterdatathread.*  ReaderSorter 读线程：FIFO → µV WaveformBlock(C,T) → 有界队列
│   ├── fifo_block_source.h BlockSource 的 FIFO 实现
│   ├── spike_sort_module.* 单例：菜单入口 + 常驻读线程 + 状态仓 + 窗口
│   └── sortermodulewindow.*  工具窗口：控制栏 + 三标签页 + 状态栏
└── tests/                  （预留）
```

依赖方向单向：`integration → app → core`。核心算法改动不触碰 RHX。

## 2. 数据通路

```
WaveformProcessorThread（XPU 滤波，写 HIGH）→ commitNewData()
        │  通知所有 reader
        ▼
WaveformFifo::ReaderSorter
        ▼
SorterDataThread.run()
   requestReadNewData(ReaderSorter, 128*N)
   每通道 copyGpuAmplifierDataRaw → (raw-32768)*0.195 → blk.row(ch)   # (C,T) 行优先
   freeOldData(ReaderSorter)        # ★ 拷贝完立即释放，先于入队
   pushBounded(blk)                 # 满丢最旧 + dropped 计数，绝不反压
        ▼
有界队列（kMaxBlocks=512，与独立程序一致；默认读全通道）
        ▼
FifoBlockSource → app::Worker.loop()（与独立程序同一份循环）
   record_trace → 每 32 块估阈值(MAD×倍数) → 12000 样本预热 → OnlineSorter::process_block
   检波在引擎线程；拟合在 ThreadPool（异步）
        ▼
StateStore（mutex）
        ▼
SorterModuleWindow QTimer(40ms) → 仅刷新当前标签页 → 面板绘制
```

### 线程安全红线
- 读线程只做：读 FIFO + 转换 + 入队；**拷贝完立即 `freeOldData`**。
- 队列满丢最旧（显示帧），**绝不反向阻塞 RHX**，不影响 `.rhd` 录盘。
- 检波在引擎线程，拟合在 `ThreadPool` 异步；`StateStore` 用 mutex 保护。
- **模块停用/关窗时读线程仍 dummy-drain**（`requestReadNewData + freeOldData`）。
  否则 `ReaderSorter` 的 memory 游标会钉住 `freeWords`，即使不开窗也会在 ~45 s 溢出。
  因此读线程在 `ControlWindow::createMenus()` 安装菜单时就启动，停止采集或单独关窗时继续运行。
- 退出程序时，`BoardSelectDialog` 在释放控制器前调用 `SpikeSortModule::shutdown()`。
  分选窗口及其 Worker 先销毁，读线程停止并退出后，控制器才能释放 `WaveformFifo`。
  主窗口在关闭时请求停止，等事件循环返回后再由 `BoardSelectDialog` 销毁，确保采集收尾时波形控件仍然有效。

## 3. RHX 接入点

| 文件 | 改动 | 作用 |
|---|---|---|
| `IntanRHX.pro` | `include($$PWD/SpikeSort/spike_sort.pri)` | 把文件夹源码编进工程 |
| `Engine/Processing/waveformfifo.h` | enum 增 `ReaderSorter` | 注册新 reader（数组按 `NumberOfReaders` 自动扩缩） |
| `Engine/Processing/controllerinterface.h` | `getWaveformFifo()` 公有 accessor | 读线程访问私有 `waveformFifo` |
| `GUI/Windows/controlwindow.cpp` | include + `toolsMenu->addAction(SpikeSortModule::menuAction(...))` | 加菜单项，并启动常驻读线程 |
| `GUI/Dialogs/boardselectdialog.cpp` | 析构时调用 `SpikeSortModule::shutdown(controllerInterface)` | 在控制器释放 FIFO 前回收分选模块 |

分选窗口的 Qt 父对象是主窗口，模块通过 `QPointer` 跟踪其生命周期。
读线程靠 `requestReadNewData` 返回值感知运行/停止，RHX 的 `resetBuffer/pauseBuffer` 泛型遍历自动覆盖新 reader。

退出回归检查可使用 RHD 和 RHS Demo。每项重新启动程序，检查进程能正常退出。

1. 不打开 Spike Sort，持续采集超过 45 秒，确认没有缓冲区溢出，再停止并退出。
2. 采集中关闭并重开 Spike Sort，确认采集未中断且 Spike 计数恢复增长。停止再启动采集后再次检查。
3. 保持分选窗口打开，分别在采集中和停止采集后关闭主窗口。
4. 进入主窗口后不开始采集就退出。另一次采集停止后点击 Rewind，在波形回看过程中退出。

## 4. 构建

随 RHX 主工程一起编译（qmake 已 include 本文件夹的 `.pri`）：

```bat
:: MSVC + Qt 6.10.1 (msvc2022_64)
qmake IntanRHX.pro CONFIG+=release
nmake
```

- C++17（RHX 主工程已设）；Eigen header-only；MSVC 需 `/utf-8`（中文注释，`.pri` 已加）。
- 核心/面板与独立程序 `repo/cpp` 同源；`core/` 与 `repo/cpp` 逐字节一致以守住检波/predict 对拍契约。

## 5. 与独立程序同源

`core/` 与 `app/`（除 RHX 专属胶水）与独立仓库 `repo/cpp` 共享。建议用 git subtree 双向同步：
独立程序保留 `main.cpp/rhx_client/mock_source`（TCP/Mock 源），RHX 内嵌用 `FifoBlockSource`。
`Worker` 经 `BlockSource` 接口复用**同一份分选循环**，避免逻辑漂移。

## 6. 许可证

分选核心 MIT，链接进 GPLv3 的 RHX 兼容；组合二进制按 GPLv3 分发。vendored 文件保留 MIT 声明。
