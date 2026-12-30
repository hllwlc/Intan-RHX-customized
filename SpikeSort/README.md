# SpikeSort — RHX 内嵌实时分选模块

把 C++/Qt6 实时 Spike 分选软件作为**自包含文件夹**集成进 Intan RHX。日常分选迭代只改本文件夹；
RHX 核心里的接入钩子和修正列在第 3 节。给做实验的人看的说明在 `使用说明.md`。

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
├── app/                    界面与状态（不依赖 RHX）
│   ├── block_source.h      波形块数据源接口
│   ├── worker.*            分选循环：检波、异步拟合、写状态仓、放电触发、事件导出
│   ├── state_store.*       线程安全状态仓；freeze() 复制一份给「冻结画面」，numbers() 是界面数字的唯一来源
│   ├── analysis.*          自相关、间隔、刺激响应、功率谱（纯函数，无 Qt）
│   ├── hud.* / theme.h     卡片、指标、状态灯、图标；深色样式与配色
│   ├── plots.*             示波条、叠加波形、三维特征、直方图、单元形状
│   ├── array_scene.*       总览的立体电极阵列
│   ├── live_raster.*       总览的滚动点阵与群体发放
│   ├── overview_panel.*    总览页（指标、阵列、点阵、当前通道、活跃榜）
│   ├── multi_channel_panel.* / row_view_panel.* / single_channel_panel.*
│   ├── raster_panel.* / map_panel.* / channel_map.*   点阵页、电极图页、构型表与没有构型表时的排法
│   ├── unit_panel.* / response_panel.* / spectrum_panel.*   单元分析、刺激响应、频谱
│   ├── report.*            小结网页
│   ├── spike_log.*         事件 CSV 与单元汇总表（后台线程写盘）
│   ├── burst_trigger.h     放电触发判据
│   └── settings.h          模块自己的偏好（环境变量 SPIKESORT_SETTINGS 可改到别的 ini，测试用）
├── integration/            RHX 专属胶水
│   ├── sorterdatathread.*  ReaderSorter 读线程：FIFO → µV WaveformBlock(C,T) → 有界队列
│   ├── fifo_block_source.h BlockSource 的 FIFO 实现
│   ├── spike_sort_module.* 单例：常驻读线程 + 状态仓 + 窗口 + 菜单项
│   └── sortermodulewindow.*  主窗口：顶栏、左侧导航、设置区、九个页面、状态栏、快捷键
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
   另带：数字输入字（刺激响应用）、当前通道的 WIDE 频段（频谱用）、通道表版本号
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
SorterModuleWindow QTimer(40ms，关窗即停) → 仅刷新当前页 → 面板绘制（全部 QPainter/CPU）
```

### 线程安全红线
- 读线程只做：读 FIFO + 转换 + 入队；**拷贝完立即 `freeOldData`**。
- 队列满丢最旧（显示帧），**绝不反向阻塞 RHX**，不影响 `.rhd` 录盘。
- 检波在引擎线程，拟合在 `ThreadPool` 异步；`StateStore` 用 mutex 保护。
- **模块停用/关窗时读线程仍 dummy-drain**（`requestReadNewData + freeOldData`）。
  否则 `ReaderSorter` 的 memory 游标会钉住 `freeWords`，即使不开窗也会在 ~45 s 溢出。
  因此读线程在 `ControlWindow::createMenus()` 安装菜单时就启动（早于任何采集），常驻不退出。

- 读线程从申请到释放期间持有 `WaveformFifo::sorterReaderMutex`；停采、清空、重扫也取这把锁。
- 换头台后通道表版本加一，`Worker` 只处理版本相同的块；换表走 `Worker::change_layout()`。

### 界面红线
- 界面线程单次不要超过约 50 ms：长的活分批做（`work_response`、逐通道页轮流刷新、时频图回填），写文件放 `QThreadPool`。
- 写成数字的都从 `StateStore::numbers()` 取，约 0.4 秒更新一次，同一屏不会出现两个不同的发放率。
- 颜色不能是唯一区分：单元另有固定形状和编号，坏道画斜线，状态有图形和文字。用户里有红绿色弱。
- 没有构型表、没有数据、演示数据都要在画面上写明，不画假的。

### 生命周期红线
- 拟合任务各自持有 `shared_ptr<ChannelModel>`；`OnlineSorter::fit_pool_` 必须是最后一个成员（最先析构）。
- `SpikeSortModule::stopThreads()` 接在 `aboutToQuit` 上，必须早于 `ControllerInterface` 释放 `WaveformFifo`。
- `signalSources` 只在界面线程读（构造时与 `rescanFinished`），读线程只用加锁的 `plan_`。

- 导出停止时先 `detach_log()` 关收件口，再在后台收尾。
- **不要在本模块用 `exec()` 或 `QMessageBox::information()` 这类阻塞对话框。** RHX 的采集循环跑在界面线程，
  对话框开着约 15 秒缓冲区就会满，RHX 会自动停录。一律用非模态的 `show()`，
  这样也不会挡住主窗口的停止按钮。
- 提示条浮在页面下沿，不进版面，否则按钮会跟着挪位置。
- 停采后要马上重新开始的（例如采集中点「放电自动录」），等 `ControllerInterface::haveStopped`，不要只看 `state->running`。

### 数字口径
- 时间一律用样本时钟；「本段」= 上次清除数据或换算法以来，换算法会开新段，新旧单元编号不混计。
- 发放率分母是真正分选过的时长（扣掉丢块）；单元的分母从它首次出现算起。
- 每段连续数据有一个编号（`span`），丢块或重新采集后加一；间隔、自相关、波形、宽带频谱都不跨段。
- 触发和数据块都带采集轮次（`run`）：重新采集后时间戳从零算起，上一轮迟到的触发一律不认。
- 发放率历史里 −1 是没有数据，0 是没有放电。
- 刺激响应：触发时刻落在格线上，窗口两头取整格；全通道图和单通道图共用 `response_bin()`。「有响应」用条件二项检验（给定基线与该格的总峰数）乘以比较的格数，低于 1% 才说。
- 触发录制的 `.rhd` 以触发时刻为 0，与事件 CSV 差一个每段不同的固定值，记在 `*_录音对照.csv`。
- 坏道（噪声 > 3 倍参考值；或 < 1/4 参考值且 < 3 µV；或接近 0）单列，不进中位数、活跃排名和放电触发。
  参考值平时是中位数；一半以上通道松掉乱跳、中位数超过 60 µV 且是下四分位数的 3 倍以上时，改用下四分位数。
- 单元跨次建模的编号按「形状＋大小」一起比对（`template_distance`），不能只比形状，否则同一道上大小不同的单元会串号。
- 特大波形（多半是刺激伪迹）：不到 8% 又比其余波形大 3 倍以上的不参与建模；其余范数超过中位数 3 倍的，算主成分时压低分量。
- 新旧单元对号求整体最小代价，配不上（相差超过 0.5）的算新单元。两个单元同时大幅变大时，和「旧的消失、来了个更大的」在数据上分不开，会优先保留完全吻合的那一对。
- 界面按此刻的噪声、阈值评定，CSV 按导出期间平均评定，两者可能不同，表头已写明。
- 评定规则只有一份：`grade_unit()`。波形清楚但放电还少的记「暂定合格」，与「合格」分开计数。

## 3. RHX 核心的钩子

| 文件 | 改动 | 作用 |
|---|---|---|
| `IntanRHX.pro` | `include($$PWD/SpikeSort/spike_sort.pri)` | 把文件夹源码编进工程 |
| `Engine/Processing/waveformfifo.h` | enum 增 `ReaderSorter` | 注册新 reader（数组按 `NumberOfReaders` 自动扩缩） |
| `Engine/Processing/controllerinterface.h` | `getWaveformFifo()` 公有 accessor | 读线程访问私有 `waveformFifo` |
| `Engine/Processing/waveformfifo.{h,cpp}` | `sorterReaderMutex`；`getRunNumber()`；`pauseBuffer()` 只在申请成功后释放 | 停采、重扫时不和分选读线程抢同一段缓冲；分得清数据是哪一轮采集的 |
| `Engine/Processing/systemstate.h`、`sortertriggerqueue.h` | `sorterTriggerArmed`、`sorterTriggers`、`controllerBusy`、`closing`；运行和录音状态改为 `std::atomic` | 放电触发带时间戳和轮次传给写盘线程；标出「已按停止、还在写最后的数据」 |
| `Engine/Processing/commandparser.{h,cpp}` | 三个入口先问 `defer()` | 收尾期间到达的命令排成一队，写完后按次序执行；停止会清掉排队的启动；手动刺激触发从不排队 |
| `Engine/Processing/controllerinterface.{h,cpp}` | `controllerBusy`、`becameIdle()`；停采时先让波形线程处理完已收到的数据 | 停稳之前不会重新开始或重扫 |
| `Engine/Threads/waveformprocessorthread.{h,cpp}` | 原子状态 `Stopped / Running / Finishing` | 电脑慢时，已收到的最后几秒也进录音；缓冲一直满时不会卡住停止 |
| `Engine/Processing/SaveManagers/savemanager.{h,cpp}` 等 | 文件名已存在就往后挪一秒 | 同一秒里两段录音不会互相覆盖 |
| `Engine/Processing/SaveManagers/savefile.{h,cpp}` | 记录写盘、重开文件是否失败；指针和计数都有初值 | 盘写满或断开时能发现，且不越界 |
| `Engine/Processing/SaveManagers/fileper*.cpp` | 文件头对象写完就释放 | 原来每次录音漏一份 |
| `Engine/Threads/savetodiskthread.{h,cpp}` | 见下 | 录音安全 |
| `GUI/Windows/controlwindow.{h,cpp}` | `sorterTriggeredRecordSlot()`；`SpikeSortModule::attach()` 与 `menuAction()` | 放电自动录；常驻读线程；菜单项 |
| `GUI/Windows/controlwindow.{h,cpp}`、`GUI/Dialogs/boardselectdialog.cpp` | 采集中关窗先停采，等 `runController()` 返回后再关；主窗口改由 `BoardSelectDialog` 在事件循环结束后释放，释放前先 `SpikeSortModule::shutdown()` | 采集循环还在用主窗口时就释放会崩溃；在循环里处理退出请求，进程会没有窗口却不结束（后半部分来自 `feat/qt-60-spike-theme`） |

写盘线程的改动：

- `findTrigger()` 开头一个分支：armed 时按 `sorterTriggers` 里的时间戳开录和收尾，其余逻辑（触发前缓冲、再次等待）沿用 RHX。
- 写盘失败就停录并弹出说明；关闭文件时最后一次写入也检查。
- 收到停止后先把缓冲里已有的数据写完再关文件。原版直接关，盘慢时会少录最后一段。
- 打不开存盘位置时线程转为空闲。原版会结束线程、留下悬空指针，下一次 Run 就崩。
- 启停用一个三态标志，写完、关完文件才算停下。是否在触发中由写盘线程自己记，不受停止命令影响：停采时排队的放电仍各成一个文件。
- 触发可以晚到：队列给出真实时刻，预录从缓冲历史里往前取。
- 状态栏加「磁盘剩余、约还能录几分钟」，并用 `diskSpace` 信号告诉本模块。

深色主题（`GUI/rhxtheme.*`、图标、`main.cpp`）也来自 `feat/qt-60-spike-theme`。`Engine` 与 `GUI` 其余部分未改：
窗口由模块单例持有，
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

`SpikeSort/tests/run_tests.sh`（加 `address` 或 `thread` 开检查器；各文件并行编译、各组并行运行）。只跑某几组：`core_tests <组名>…`，`--list` 列出全部。全部用合成数据，不含真实录音。改 `core/` 或 `app/` 的非界面代码后必跑。

## 5. 与独立程序同源

`core/` 与 `app/`（除 RHX 专属胶水）与独立仓库 `repo/cpp` 共享。建议用 git subtree 双向同步：
独立程序保留 `main.cpp/rhx_client/mock_source`（TCP/Mock 源），RHX 内嵌用 `FifoBlockSource`。
`Worker` 经 `BlockSource` 接口复用**同一份分选循环**，避免逻辑漂移。

## 6. 许可证

分选核心 MIT，链接进 GPLv3 的 RHX 兼容；组合二进制按 GPLv3 分发。vendored 文件保留 MIT 声明。
