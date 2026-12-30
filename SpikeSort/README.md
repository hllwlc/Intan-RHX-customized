# SpikeSort — RHX 内嵌实时分选模块

把 C++/Qt6 实时 Spike 分选软件作为**自包含文件夹**集成进 Intan RHX。日常分选迭代只改本文件夹；
RHX 核心仅有 4 处一次性、稳定的接入钩子。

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
│   ├── multi_channel_panel.*   多通道视图（每页 32–1024 道）
│   ├── raster_panel.*      点阵图
│   ├── map_panel.* / channel_map.*  电极图与构型表（CSV）
│   ├── spike_log.*         事件 CSV 与单元汇总表（后台线程写盘）
│   ├── burst_trigger.h     放电触发判据
│   └── theme.h             浅色样式与色弱友好配色
├── integration/            RHX 专属胶水
│   ├── sorterdatathread.*  ReaderSorter 读线程：FIFO → µV WaveformBlock(C,T) → 有界队列
│   ├── fifo_block_source.h BlockSource 的 FIFO 实现
│   ├── spike_sort_module.* 单例：菜单入口 + 常驻读线程 + 状态仓 + 窗口
│   └── sortermodulewindow.*  工具窗口：控制栏 + 五标签页 + 状态栏
└── tests/                  回归测试：run_tests.sh（Mac/Linux）、core_tests.pro（Windows）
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
   record_block → 0.4 s 预热 → 噪声每道约 1 s 重估一次（分摊到各块）→ 阈值 → OnlineSorter::process_block
   检波在引擎线程；拟合在 ThreadPool（异步，先到先拟合）
        ▼
StateStore（mutex）
        ▼
SorterModuleWindow QTimer(40ms，关窗即停) → 仅刷新当前标签页 → 面板绘制
```

### 线程安全红线
- 读线程只做：读 FIFO + 转换 + 入队；**拷贝完立即 `freeOldData`**。
- 队列满丢最旧（显示帧），**绝不反向阻塞 RHX**，不影响 `.rhd` 录盘。
- 检波在引擎线程，拟合在 `ThreadPool` 异步；`StateStore` 用 mutex 保护。
- **模块停用/关窗时读线程仍 dummy-drain**（`requestReadNewData + freeOldData`）。
  否则 `ReaderSorter` 的 memory 游标会钉住 `freeWords`，即使不开窗也会在 ~45 s 溢出。
  因此读线程在 `ControlWindow::createMenus()` 安装菜单时就启动（早于任何采集），常驻不退出。

### 生命周期红线
- 拟合任务各自持有 `shared_ptr<ChannelModel>`；`OnlineSorter::fit_pool_` 必须是最后一个成员（最先析构）。
- `SpikeSortModule::stopThreads()` 接在 `aboutToQuit` 上，必须早于 `ControllerInterface` 释放 `WaveformFifo`。
- `signalSources` 只在界面线程读（构造时与 `rescanFinished`），读线程只用加锁的 `plan_`。

- **不要在本模块用 `exec()` 或 `QMessageBox::information()` 这类阻塞对话框。** RHX 的采集循环跑在界面线程，
  对话框开着约 15 秒缓冲区就会满，RHX 会自动停录。一律用非模态的 `show()`，
  这样也不会挡住主窗口的停止按钮。

### 数字口径
- 时间一律用样本时钟；「本段」= 上次清除数据或换算法以来，换算法会开新段，新旧单元编号不混计。
- 发放率分母是真正分选过的时长（扣掉丢块）；单元的分母从它首次出现算起。
- 触发录制的 `.rhd` 以触发时刻为 0，与事件 CSV 差一个每段不同的固定值，记在 `*_录音对照.csv`。
- 坏道（噪声 > 3 倍参考值；或 < 1/4 参考值且 < 3 µV；或接近 0）单列，不进中位数、活跃排名和放电触发。
  参考值平时是中位数；一半以上通道松掉乱跳、中位数超过 60 µV 且是下四分位数的 3 倍以上时，改用下四分位数。
- 单元跨次建模的编号按「形状＋大小」一起比对（`template_distance`），不能只比形状，否则同一道上大小不同的单元会串号。
- 特大波形（多半是刺激伪迹）：不到 8% 又比其余波形大 3 倍以上的不参与建模；其余范数超过中位数 3 倍的，算主成分时压低分量。
- 评定规则只有一份：`grade_unit()`。波形清楚但放电还少的记「暂定合格」，与「合格」分开计数。

## 3. RHX 核心的钩子

| 文件 | 改动 | 作用 |
|---|---|---|
| `IntanRHX.pro` | `include($$PWD/SpikeSort/spike_sort.pri)` | 把文件夹源码编进工程 |
| `Engine/Processing/waveformfifo.h` | enum 增 `ReaderSorter` | 注册新 reader（数组按 `NumberOfReaders` 自动扩缩） |
| `Engine/Processing/controllerinterface.h` | `getWaveformFifo()` 公有 accessor | 读线程访问私有 `waveformFifo` |
| `Engine/Processing/systemstate.h` | `sorterTriggerArmed / sorterTriggerActive` | 放电触发信号 |
| `Engine/Processing/commandparser.cpp` | `stop` 时清掉放电触发 | 停止后马上重新采集也不会串用 |
| `Engine/Processing/SaveManagers/savefile.{h,cpp}`、`Engine/Threads/savetodiskthread.{h,cpp}` | 写盘和关文件时检查是否成功；失败就停录并弹出说明；状态栏加「磁盘剩余、约还能录几分钟」 | 原版在录音盘写满或断开后不停录也不提示，之后的数据全丢 |
| `Engine/Threads/savetodiskthread.{h,cpp}` | `findTrigger()` 开头一个分支、状态栏文字、`sorterTriggerRecorded` 信号 | armed 时用放电触发，其余逻辑（触发前缓冲、收尾、再次等待）沿用 RHX |
| `GUI/Windows/controlwindow.{h,cpp}` | `sorterTriggeredRecordSlot()` | 覆盖确认 → 置 armed → 触发录制，采集停止后自动清除 |
| `GUI/Windows/controlwindow.cpp`、`GUI/Dialogs/boardselectdialog.cpp` | 采集中关窗先停采，等 `runController()` 返回后再关；主窗口改由 `BoardSelectDialog` 在事件循环结束后释放，释放前先 `SpikeSortModule::shutdown()` | 采集循环还在用主窗口时就释放会崩溃；在循环里处理退出请求，进程会没有窗口却不结束（后半部分移植自 `feat/qt-60-spike-theme` 的 2cdfe08） |
| `GUI/Windows/controlwindow.cpp` | include + `toolsMenu->addAction(SpikeSortModule::menuAction(...))` | 加菜单项，并启动常驻读线程 |

`main.cpp` **未改动**，`controllerinterface.cpp` 只加一行（停采时把写盘线程的报错送到界面）：窗口由模块单例持有，
读线程靠 `requestReadNewData` 返回值感知运行/停止，RHX 的 `resetBuffer/pauseBuffer` 泛型遍历自动覆盖新 reader。

## 4. 构建

随 RHX 主工程一起编译（qmake 已 include 本文件夹的 `.pri`）：

```bat
:: MSVC + Qt 6.10.1 (msvc2022_64)
qmake IntanRHX.pro CONFIG+=release
nmake
```

- C++17（RHX 主工程已设）；Eigen header-only；MSVC 需 `/utf-8`（中文注释，`.pri` 已加）。
- 核心/面板与独立程序 `repo/cpp` 同源；`core/` 原与 `repo/cpp` 逐字节一致；本分支改了 `core/`（崩溃修复、K-means 拒绝半径、同步伪迹及其余波、特大波形不带歪主成分、单元对号看大小、按采样率换算窗长），需同步回 `repo/cpp` 后再对拍。

### 回归测试

`SpikeSort/tests/run_tests.sh`（加 `address` 或 `thread` 开检查器）。全部用合成数据，不含真实录音。改 `core/` 或 `app/` 的非界面代码后必跑。

## 5. 与独立程序同源

`core/` 与 `app/`（除 RHX 专属胶水）与独立仓库 `repo/cpp` 共享。建议用 git subtree 双向同步：
独立程序保留 `main.cpp/rhx_client/mock_source`（TCP/Mock 源），RHX 内嵌用 `FifoBlockSource`。
`Worker` 经 `BlockSource` 接口复用**同一份分选循环**，避免逻辑漂移。

## 6. 许可证

分选核心 MIT，链接进 GPLv3 的 RHX 兼容；组合二进制按 GPLv3 分发。vendored 文件保留 MIT 声明。
