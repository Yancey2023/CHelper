# 性能测量记录

## 2026-11-29 跨端首轮审计

Android 使用提交 `a5b9d05b` 的独立 R8 性能包，在 M098FE 的 Android 17 上复测。`FrameBenchmarks` 的四个场景均通过，分别预热三轮和测量五轮。

| 场景 | CPU P95 | 帧期限 P99 overrun | 当前结论 |
| --- | ---: | ---: | --- |
| 设置进入、滚动、返回 | 2.110 ms | -7.330 ms | 本轮达到帧期限目标 |
| 公开命令库展开、滚动 | 2.532 ms | -4.608 ms | 本轮达到帧期限目标 |
| 命令输入 | 3.540 ms | -0.836 ms | 本轮达到帧期限目标 |
| 长命令单行滚动 | 7.625 ms | +10.003 ms | 未达到帧期限目标 |

长命令的五轮 Perfetto 测量区间内有 52/2,374 帧超时（2.19%），最大超时 22.51 ms。其中有 20 帧标记为 `App Deadline Missed`，另有 20 帧标记为 `SurfaceFlinger Scheduling, App Resynced Jitter`。应用自身超时最大的三帧中，主线程实际执行了 31.20–31.88 ms，等待调度仅 0.29–0.35 ms。选取其中一帧向下展开，`AndroidOwner:draw` 占 24.98 ms，RenderThread 执行 0.57 ms。同期带 SurfaceFlinger 调度标签的超时帧，主线程执行时间为 1.59–5.73 ms。 [逐帧查询](../performance/android-frame-audit.sql)

同一台 M098FE 上，用手机已安装的独立性能包复测 `longCommandScroll`，五轮有 52/2,422 帧超时（2.15%），最大超时 20.46 ms。Macrobenchmark 的整帧 CPU P95 为 7.57 ms，期限 P99 超时 10.22 ms。应用自身超时最大的三帧中，主线程实际执行 30.34–31.79 ms，等待调度 0.30–0.36 ms，RenderThread 实际执行 0.49–0.64 ms。最慢帧的 `AndroidOwner:draw` 片段耗时 25.66 ms。该次复核使用的 APK SHA-256 前缀为 `acfc34d9`。逐帧报告位于 `build/mise-validation/ui-jank-audit/*.recheck.csv`，运行日志为 `android-long-scroll-recheck.log`。

从当前源码重建基准包，安装后核对 APK 的 SHA-256 前缀为 `73efd57d`。标准流程获得的首轮有 11/482 帧超时（2.28%），最长超时 22.64 ms。四帧标为 `App Deadline Missed`，其 `AndroidOwner:draw` 为 23.44–27.07 ms，`AndroidOwner:measureAndLayout` 为 0.06–0.07 ms。第二轮的可选进程内轨迹写出失败，该次运行仅保留了首轮的完整轨迹。一次预演另验证了长命令、单行编辑器和字形缓存均能进入计时。日志及逐帧报告位于 `build/mise-validation/ui-jank-audit/android-current-baseline-*.log`、`android-current-partial-audit.log` 及对应 CSV。 [AndroidX 进程内采集流程](https://github.com/androidx/androidx/blob/androidx-main/benchmark/benchmark-common/src/main/java/androidx/benchmark/perfetto/PerfettoCaptureWrapper.kt)

准备流程随后改为核对真实编辑器中的完整命令及字形缓存，并复用仍打开的单行编辑器。新版运行器已构建，后续测试因设备前台切换停在预热阶段。上述耗时仍以已采集的单轮轨迹为准。

复核已有的配置切换轨迹时，展开悬浮窗的 38 个有期限应用帧中有 10 个超时，最长超时 18.87 ms。超时最多的四帧中，`AndroidOwner:draw` 的墙钟耗时为 16.84–19.41 ms，主线程实际执行 `doFrame` 的时间为 17.19–18.97 ms，另有 2.97–7.26 ms 处于可运行但未获调度的状态。同期 RenderThread 每帧实际执行约 1.12–1.64 ms。旋转轨迹有 4/8 帧超时，最慢帧的 UI 工作片段为 19.82 ms，其中 CPU 执行 15.82 ms。

Web 输入将每次替换的编辑值和 token 保存为浅响应式快照，并按同色区间切片生成高亮。比较同一批合成 token 的 35 次交替调用，5,000 字符的高亮分段 P95 从 1.226 ms 降至 0.024 ms，100,000 字符从 28.491 ms 降至 0.276 ms。探针校验两版生成的高亮片段相同，数值限于分段函数。Edge 无头生产包采样覆盖连续输入、长命令粘贴、补全滚动、小视口 IME 和主题切换，前三类的帧回调间隔 P95 均约为 6.2 ms。另一次小视口软键盘预览探针在打开期间记录到 95 次 ResizeObserver 回调及 3 次通知循环，单次回调最长 1.9 ms。

Windows 使用隔离数据启动当前版本，通过 PresentMon 2.6.0 捕获 16 次离散的窗口尺寸切换。127 条呈现事件中，16 条有 `MsUntilDisplayed`，这些样本从提交到显示耗时 5.14–5.45 ms。该窗口在两次缩放之间有约 450 ms 停顿，连续拖动的帧期限和其余 Windows 交互需要另测。

原始结果在本机 `build/mise-validation/ui-jank-audit/`。旧 Android 设备、移动浏览器中的真实窗口呈现及其余交互仍需补测。 [跨端场景清单](performance.md#跨端场景清单)

### 浏览器窗口和 Qt 补测

在 Windows 的 Edge 158 可见窗口中，补全列表以约 165 Hz 的浏览器 VSync 连续往返滚动 1,800 像素，Scroll Jank V4 记录 **1/623 帧卡顿**。该帧错过两个 VSync，Chromium 同时标记了输入帧交付减速和快速滚动。连续输入有两组原始轨迹，每组 84 次按键都有呈现反馈。各轮按键到呈现 P95 为 18.85–37.06 ms，最长 60.06 ms。第一组最慢的输入耗时 52.79 ms，其中渲染主线程处理 18.53 ms，合成帧提交到呈现阶段 28.96 ms。该事件内有一个 4.55 ms 的浏览器布局片段。

固定输入 `give @s minecraft:diamond` 的前缀，对照保留补全滚动容器的候选和原实现。两版均在新查询时把滚动位移从 600 重置到 0，并显示正确条目。四轮各 70 次按键，原版输入到呈现 P95 为 21.65、20.08 ms，候选为 21.38、23.22 ms。候选未显示稳定收益，已撤回。

文档站从本地 VitePress 生产包运行，三轮连续滚动内核文档共获得 726 个 Scroll Jank V4 帧，未观察到卡顿帧。首页首次内容绘制在两轮有记录的会话中为 472 和 500 ms，第三轮缺少该指标。首次进入文档的三轮均有一个 55–70 ms 的主线程长任务，首轮其中的布局片段为 42.20 ms。模拟更新日志首次请求失败、重试后渲染 250 节内容，三轮均显示完整结果，未记录 50 ms 以上的长任务。

Qt 合并文本和光标信号重复提交的同一快照，并将补全行文字和图标转换推迟到模型取值时。用 Windows UI Automation 交错测量两个版本，每轮 385 次物品和方块 ID 前缀输入。输入控件调用耗时 P95 从 4.34–4.63 ms 降到 1.69–1.70 ms。两版均能读到 `minecraft:diamond - 钻石`，点击后写回 `give @s minecraft:diamond`。最慢一次调用仍有 12.43 ms。该计时覆盖输入控件与同步处理，屏幕呈现需要独立测量。

原始窗口轨迹、Qt 样本和对照日志在 `build/mise-validation/ui-jank-audit/`。 [Chromium 帧分析查询](../performance/chromium-frame-audit.sql)

### Windows Compose 编辑器实际呈现

独立可见窗口运行共享 `ComposeCommandEditor`，使用固定高亮 token，分别测量短文本替换、通过移动光标滚动 4,927 字符的单行命令，以及编辑器主题切换。以同一个 Windows 性能计数器标记交互边界，按目标进程和 DXGI 交换链匹配 PresentMon 2.6.0 的提交和呈现记录。正式入口中的导航、命令内核和补全加载需要在实际应用中单测。 [PresentMon 指标说明](https://github.com/GameTechDev/PresentMon/blob/main/README-ConsoleApplication.md)

首轮原版长命令滚动呈现了 204 帧。203 个区间中有 2 个超过 9.1 ms（约 1.5 个刷新周期），P95 为 6.11 ms，最长 18.29 ms。这两次显示长间隔对应的应用提交间隔为 14.77 和 13.33 ms，后一帧 GPU 活跃时间分别为 0.81 和 1.39 ms。长间隔已在提交阶段出现，呈现队列还放大了第二次间隔。短文本替换的 238 次提交中有 2 次未显示。主题切换的 348 次提交中均有呈现反馈，切换之间的停顿单独保留。

用相同 202 次光标移动交错复测。复用 Foundation 无样式布局和跳过空错误绘制同时启用时，两轮分别出现 25/203 和 55/203 个长显示间隔，原版为 17/203 和 14/203。两版在这个场景的提交都获得呈现反馈，长间隔反映了交互节奏变慢。复用布局的改动已撤回。单独跳过空错误绘制的两轮为 5/203 和 14/203，夹在中间的原版为 5/203。保留跳过空绘制以省去该路径的裁剪、位移和状态读取，这几轮尚不足以确认稳定的帧间隔收益。

同一夹具另做字形绘制诊断。第一次主题切换前重录 203 次，其中 56 次的基础段落、排版输入、颜色范围和语法 token 与前一次相同。主题切换期间前景色会随动画改变。长期持有图层的候选将整轮重录从 514 次减到 359 次。在无探针的交错测试中，两轮原版有 5/203 和 28/203 个应用提交间隔超过 9.1 ms，候选有 40/203 和 34/203 个。四轮显示间隔 P95 为 12.15–12.19 ms，每轮只有 78–99 个提交获得显示反馈。长期持有图层的实现已撤回。原始记录位于 `build/mise-validation/ui-jank-audit/windows-editor-fixture/record-*/` 及 `glyph-clean-*/`。 [Compose 图层与绘制缓存](https://developer.android.com/develop/ui/compose/graphics/draw/modifiers)

第二个候选将错误下划线和字形分别缓存，并用基础段落、布局尺寸和排版输入识别等价布局。四轮无探针对照中，长命令应用提交间隔 P95 在原版为 8.24 和 8.29 ms，在候选为 8.76 和 8.80 ms。超过 9.1 ms 的提交间隔原版为 4/203 和 3/203，候选为 7/203 和 9/203。四轮的显示反馈覆盖 90–204 个提交，显示间隔受覆盖差异影响。此候选也已撤回。保留的 Windows 回归在同一条长命令上分别切换主题和语法 token，并从实际绘制像素核对换色。记录位于 `build/mise-validation/ui-jank-audit/windows-editor-fixture/glyph-isolated-*/`。

另一次对照允许滚动消耗已预取的高亮范围，接近边缘时再补齐两侧余量。测试窗口在四轮中均置顶，各轮 204 次长命令提交都获得显示反馈。原版显示间隔 P95 为 6.12 和 6.13 ms，只调整高亮范围时为 6.14 和 6.11 ms。超过 9.1 ms 的显示间隔分别为 3/203、9/203 和 6/203、1/203。两轮独立的 JFR 方法跟踪均记录了 202 次 `highlightCommand`，确认只调整预取范围仍会触发同样次数的高亮构建。记录及跟踪位于 `build/mise-validation/ui-jank-audit/windows-editor-fixture/window-reserve-*/`。 [JFR 方法跟踪过滤配置](https://docs.oracle.com/en/java/javase/26/docs/api/jdk.jfr/jdk/jfr/package-summary.html)

在原有绘制缓存中增加等价布局过滤，并保留按需补齐的预取范围。同样的 202 次光标移动下，只过滤等价布局时调用 `highlightCommand` 146 次，组合改动为 99 次，比原版减少 51.0%。另四轮无探针测试均采到 204 个显示帧，原版两轮的显示间隔 P95 为 12.18 和 12.17 ms，两轮组合改动均为 6.12 ms。超过 9.1 ms 的显示间隔由 19/203、17/203 降至 2/203、2/203。同四轮中，固定节奏的短编辑显示间隔 P95 为 18.23–18.25 ms，主题切换为 6.11–6.12 ms。该结果对应独立 Windows 命令编辑器夹具。记录位于 `build/mise-validation/ui-jank-audit/windows-editor-fixture/window-layout-*/`。

保留版通过 Windows 100 项测试和共享 UI 的 JVM、Android 宿主各 137 项测试。Android R8 性能包已构建，APK 的 SHA-256 前缀为 `edd7cd96`。本轮因设备在使用，未采集该版本的 Android 真机帧数据。

### Windows 设置导航首帧

独立窗口以简化首页进入真实的共享 `SettingsContent`，并通过 `ClientNavHost` 往返八次。不启用 JVM 采样时，第一次进入到第一个显示帧为 593.69 ms。后七次进入为 6.70–16.04 ms，339 个显示间隔中有 7 个超过 9.1 ms，最长 60.72 ms。返回阶段共 427 个显示间隔，其中 3 个超过 9.1 ms。

另一次开启 JVM Flight Recorder 的诊断中，首帧在 719.54 ms 显示。在此前窗口中，AWT 事件线程记录了 1,050 次类加载。46 个该线程的执行或原生方法样本中，20 个栈含类加载，23 个含设置页组合，14 个含懒列表和子组合布局，5 个含字体或段落处理。样本类别有重叠。该帧 GPU 活跃时间为 0.40 ms。设置页首次组合、布局和同步类加载是这个夹具中优先排查的路径。完整应用首页已经绘制过中文和其他共享控件，需要在正式入口复核冷态幅度。

原始呈现轨迹位于 `build/mise-validation/ui-jank-audit/windows-editor-fixture/` 和 `build/mise-validation/ui-jank-audit/windows-settings-fixture/`。 [JFR 采样配置](https://docs.oracle.com/en/java/javase/21/jfapi/flight-recorder-configurations.html)

用共享 `HomeContent` 替换简化首页后，在固定 Temurin 27 和相同类路径下交错测试 HotSpot AOT 缓存。每次启动独立 JVM，记录从启动进程到首页布局完成的时间，并继续用 PresentMon 测量首次进入设置到首帧。缓存模式要求 JVM 加载归档，另用不存在的归档验证启动会失败。

| 模式 | 首页布局完成，两轮 | 设置首帧，两轮 |
| --- | ---: | ---: |
| 默认 JVM | 3.74 s、3.11 s | 223.06 ms、285.47 ms |
| AOT 缓存 | 1.47 s、1.33 s | 79.77 ms、89.23 ms |

AOT 归档约 62.6 MiB。两轮启用缓存的测试中，后续打开设置仍各有 7 个显示间隔超过 9.1 ms，原版为 7 和 8 个。归档用于独立夹具，发行验证还需要打包后的固定类路径和捆绑 JDK。原始记录位于 `build/mise-validation/ui-jank-audit/windows-settings-aot/`。 [JDK AOT 参数](https://docs.oracle.com/en/java/javase/26/docs/specs/man/java.html)

### Web 长文本的 Wasm 传输

用相同的真实 Wasm 和资源包在 Edge 中交错加载原版与改动版。每轮预热 8 次，再各测量 29 次带中文和 emoji 的 `say` 命令。写入命令时只取一次堆视图，语法 token 使用独立的字节数组快照，长 UTF-16 读回走浏览器解码。回归验证了保留 BOM、孤立代理码元和后续 Wasm 调用后的 token 内容。 [浏览器 UTF-16 解码标准](https://encoding.spec.whatwg.org/#interface-textdecoder)

| 500,004 个 UTF-16 码元 | 原版 P95，两轮 | 改动版 P95，两轮 |
| --- | ---: | ---: |
| 创建命令上下文，含写入和解析 | 11.9、13.0 ms | 6.3、4.5 ms |
| 读取语法高亮结果，含内核计算和快照 | 2.2、2.5 ms | 0.8、0.5 ms |
| 读回命令文本 | 15.0、15.6 ms | 2.9、2.0 ms |

可见 Edge 窗口中，原版和仅优化 Wasm 的版本完成单次同样大小的粘贴分别约需 9.45 和 9.39 秒。主线程轨迹在原生输入处理和更新高亮后各出现一个约 4.3–4.5 秒的布局片段。保留 Geist、改用通用后备字体时耗时 10.01–10.56 秒。输入层和高亮层共用系统等宽字体后，两次临时样式对照约需 1.17–1.19 秒，正式构建复测约需 1.03–1.26 秒。该用时包含基准统一的 120 ms 等待。排版选项 `optimizeSpeed` 未改善该样本。

50 万码元粘贴后的全选或删除仍可能使 Edge 渲染进程以 `0xC00000FD` 退出。直接键盘事件、隐藏高亮，以及只含一个 `contenteditable` 或 `textarea` 的最小页面都复现了崩溃。把可编辑区域的文本拆成 123 个相邻 DOM 节点后也复现。10 万码元的最小控件能够完成全选和删除。50 万码元用例仍高于交互帧预算，原始轨迹与探针日志保存在 `build/mise-validation/ui-jank-audit/`。 [Windows 退出码定义](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/debugging-a-stack-overflow)

### Web 单行编辑虚拟化

在可见的 Edge 和 Chrome 158 中测试 500,004 个 UTF-16 码元。原生整行控件在直接插入的样本中均发生渲染进程崩溃。把文本分到 975 个独立行内块后，加载用时 395–451 ms。用 CSS 跳过屏幕外行内块布局时，加载降到 81–86 ms，全选仍需 331–352 ms。分段样本由脚本写入 DOM，三个路径的粘贴耗时包含不同的插入方式。

单独的 CodeMirror 窗口通过带同样文本的剪贴板事件更新文档，只在 DOM 中渲染 2,047 个码元。粘贴到两次动画帧回调含事件发送为 78–93 ms。全选、删除和撤销分别为 16–17、17 和 17–22 ms。这些耗时来自隔离编辑器和动画回调，屏幕实际呈现及 Web 应用内核开销需要分别采集。原始对照在 `build/mise-validation/ui-jank-audit/web-codemirror-probe/`。 [CodeMirror 视口说明](https://codemirror.net/docs/guide/#viewport)

Web 应用保留整条命令和 UTF-16 选区，高亮只生成可见区间的装饰。浏览器回归使用实际剪贴板粘贴和复制，核对整个命令，并验证删除后可以撤销。编辑器依赖单独分包，gzip 后为 89.30 kB，主包从 114.72 kB 降到 114.43 kB。真实 Android 和 iOS 键盘、低性能设备的首屏与长命令横向滚动仍需测量。

用实际剪贴板在可见窗口交错测量 Web 生产包。50 万码元的粘贴事件到第二次动画帧回调，Edge 原版两轮为 1.49、1.89 秒，新版为 174、391 ms。Chrome 原版为 2.21、4.84 秒，新版为 115、169 ms。原版四轮均在全选时崩溃。新版四轮均成功复制完整命令、删除并撤销，DOM 中渲染约 2,071 个码元。主机负载在各轮之间有波动。

单独录制的 Edge 轨迹中，粘贴到第二次动画帧回调为 106 ms。剪贴板处理包含一个约 45 ms 的同步布局，Chromium 记录的首个新提交呈现约在粘贴后 178 ms。全选和删除的同口径呈现分别为 28 和 23 ms。粘贴仍会错过帧期限，剩余排版和呈现等待需要分别定位。原始记录在 `build/mise-validation/ui-jank-audit/web-codemirror-*`。

### Web 普通输入和冷启动

在 Edge 可见窗口交错对照原生编辑器与虚拟编辑器，每轮输入三次 `give @s minecraft:diamond 64`。四轮各有 84 次按键带呈现时间戳。原版输入到呈现 P95 为 27.74 和 31.31 ms，虚拟编辑器为 23.68 和 28.60 ms。这四轮未观察到普通输入因虚拟编辑器变慢。

用全新浏览器上下文模拟 80 ms 网络延迟、4 Mbit/s 下载和 4 倍 CPU 降速。两轮原版首次内容绘制为 0.92 和 0.99 秒，虚拟编辑器为 1.21 和 1.23 秒。编辑器可见的轮询时间从 1.28 秒增加到 1.57–1.59 秒，默认资源包可用从 5.69–5.72 秒增加到 6.03–6.04 秒。实验性提前下载 Wasm 和资源包缩短了两轮资源准备等待，首屏和输入框出现时间波动更大，因此保留现有请求顺序。

同一生产包中的 476,200 码元 `tellraw` JSON 样本粘贴到第二次动画帧回调约 205 ms，主线程最长任务约 201 ms。剪贴板完整复制、删除和撤销均成功，撤销后也有约 104 ms 的长任务。样本和轨迹位于 `build/mise-validation/ui-jank-audit/web-viewport-*` 与 `build/mise-validation/ui-jank-audit/web-codemirror-geometry-tellraw.log`。

在另一条 500,013 码元 `say` 样本中，单独跟踪浏览器的几何读取和原生选区操作。CodeMirror 粘贴事务写入光标时调用的第一次 `Selection.collapse()` 耗时 45.6 ms，之后应用语法装饰时的同类调用约 1.9 ms。前一次是同步布局的主要触发点。该次粘贴到第二次动画帧回调为 93.7 ms，原始调用栈在 `build/mise-validation/ui-jank-audit/web-codemirror-selection-geometry.log`。

在相同 Wasm 与资源包上分别预热 8 次并测量 29 次。476,200 码元的 `tellraw` 样本各阶段 P95 为创建上下文 92.8 ms、收集错误 20.0 ms、读取高亮 64.7 ms、释放上下文 38.6 ms。500,004 码元的 `say` 对应数据为 5.4、0.0、5.2、0.0 ms。两类输入的耗时构成不同。结构化命令分析和原生选区更新需要分别优化。原始数据位于 `build/mise-validation/ui-jank-audit/web-long-analysis-phases.log`。

### Web 软键盘预览

在 Edge 可见窗口模拟软键盘延迟上报，保持补全列表可见，每轮开合三次。把逐帧修改页面高度改为仅移动页脚及其遮罩，浏览器报告真实视口后再调整列表布局。原版虚拟列表的视口尺寸回调每轮 141–146 次，改动版均为 20 次。ResizeObserver 循环警告从 14 次降到 11 次，关闭后两版页脚均恢复到原位置。

用 4 倍 CPU 降速交错复测。浏览器上报实际尺寸前的三次预览中，原版每轮累计布局 52.99 和 55.67 ms，改动版为 0.99 和 0.80 ms。原版每轮有 39 个请求更新的帧未呈现，改动版两轮分别为 6 和 0 个。完整打开流程的累计布局从 68.14–70.25 ms 降至 14.32–17.16 ms。正常速度下的呈现统计受主机负载波动影响，尚需物理设备复测。轨迹位于 `build/mise-validation/ui-jank-audit/web-viewport-*`。

### Web 后台命令分析

使用相同 Wasm 文件和资源包，在 Edge 可见窗口交错测试 476,200 UTF-16 码元的 `tellraw`。两版编辑器均只在 DOM 中渲染 2,071 个码元，四轮均完成完整复制、删除和撤销。Worker 负责加载资源包、创建和释放上下文、语法分析及分批读取补全，高亮数组通过所有权转移交给页面。页面继续处理输入，并且只交付当前文档和查询的结果。

| 交互和指标 | 主线程版，两轮 | Worker 版，两轮 |
| --- | ---: | ---: |
| 粘贴事件到第一个新提交的呈现 | 350、496 ms | 88、154 ms |
| 粘贴到第二次动画帧回调 | 312、484 ms | 72、134 ms |
| 粘贴相关的主线程最长任务 | 299、472 ms | 62、131 ms |
| 命令结构更新 | 291、459 ms | 288、386 ms |
| 删除事件到第一个新提交的呈现 | 68、73 ms | 16、22 ms |

长粘贴时编辑状态提早呈现，内核结果稍后到达。Worker 版仍有超过 50 ms 的粘贴长任务。轨迹与日志位于 `build/mise-validation/ui-jank-audit/web-core-worker-*`。

复核 Worker 版的两条呈现轨迹，全选到新提交呈现为 26.6 和 22.8 ms，撤销为 18.9 和 19.9 ms。全选的按键处理占 8.0 和 6.7 ms，随后首个主线程合成帧的生命周期为 10.8 和 9.3 ms。撤销的按键处理为 5.0 和 5.8 ms，其中同步布局为 1.5 和 1.9 ms。同期首次粘贴的同步布局为 35.2 和 55.3 ms。按下复制键后的下一帧分别在 19.6 和 22.3 ms 呈现，剪贴板完整性由独立读回验证。

冷启动由同一本地服务器给页面和 Worker 的请求统一限速，设置 80 ms 响应延迟和 4 Mbit/s 的调度上限。两轮主线程版首屏绘制为 0.95 和 1.09 秒，Worker 版为 0.96 和 0.98 秒。内核就绪分别为 7.79–7.80 秒和 7.78–8.08 秒。该组样本未观察到稳定的首屏或内核就绪收益。

每轮输入三次 `give @s minecraft:diamond 64`，四轮各记录 84 次按键。按键到第二次动画帧回调的 P95，主线程版为 22.8 和 18.7 ms，Worker 版为 18.6 和 18.5 ms。Worker 版短分析的消息往返 P95 为 13.5 和 12.8 ms。动画回调反映主线程更新节奏，显示反馈另用呈现轨迹统计。

### Web Wasm 解析编译优化

固定 Emscripten 7.0.0、资源包和 476,200 个 UTF-16 码元的 `tellraw` 命令，在同一 Edge 进程内交替执行。每轮每种构建预热 8 次并测量 24 次。分析耗时包含解析、结构、诊断、高亮和光标查询，释放上下文单独计时。各构建的命令读回、结构、错误、补全计数及高亮摘要一致。

| 编译和链接 | 解析 P50，两轮 | 分析 P50，两轮 | 分析 P95，两轮 | Wasm gzip |
| --- | ---: | ---: | ---: | ---: |
| 全部 `-Os` | 67.2、66.5 ms | 94.2、90.5 ms | 130.2、109.4 ms | 201,974 字节 |
| 仅四个词法与解析源文件 `-O3`，链接 `-Os` | 57.2、58.8 ms | 81.4、83.5 ms | 124.3、102.2 ms | 207,913 字节 |
| 全部 `-O3` 编译，链接 `-Os` | 54.0、51.9 ms | 78.3、75.2 ms | 103.2、89.7 ms | 264,076 字节 |

当时采用了第二种方案。两轮 `tellraw` 分析 P50 降低 7.7% 和 13.6%，gzip 增加 5,939 字节。仅改链接选项的先行对照未测得稳定收益。通过 `mise run web:build` 生成的 Wasm 与第二种候选的 SHA-256 相同。这里测量的是内核执行耗时。原始记录位于 `build/mise-validation/ui-jank-audit/web-wasm-*-paired.log`。 [Emscripten 编译与链接优化](https://emscripten.org/docs/optimizing/Optimizing-Code)

可见 Edge 窗口交错运行量产包，同一条长 `tellraw` 从粘贴到命令结构更新，原版两轮为 308.5、733.3 ms，优化版为 364.1、265.6 ms。四轮均验证完整复制、删除和撤销，并在长命令内连续输入 24 字符。96 次按键均匹配到后续呈现，原版两轮按键到首次新提交呈现 P95 为 20.0、25.1 ms，优化版为 24.8、20.7 ms，未观察到稳定的呈现改善。发送分析请求的同步 `postMessage` 耗时 P95 为 0.4–1.5 ms，每轮 24 次输入合并为 6–9 个完整文档请求。

原版最慢一次连续输入等待呈现 125.3 ms。该次浏览器输入任务耗时 59.5 ms，包含 11.6 ms 同步布局，之后 CodeMirror 的 `MutationObserver` 回调用时 41.5 ms。优化版也观测到同一回调用时 12.4 ms，对应按键到呈现 31.4 ms。原始日志和轨迹位于 `build/mise-validation/ui-jank-audit/web-selective-wasm-*`。

生产包随后将体积设为优先目标。使用 Emscripten 7.0.0 重建同一套 Web 内核，并用 gzip 级别 6 比较生成的 Wasm。

| 编译和链接 | Wasm 字节数 | gzip 字节数 |
| --- | ---: | ---: |
| 四个源文件 `-O3`，其余 `-Os`，链接 `-Os` | 556,954 | 210,146 |
| 全部 `-Os` | 540,364 | 204,081 |
| 全部 `-Oz` | 421,045 | 172,103 |

生产包现在统一使用 `-Oz` 编译和链接。Wasm 原始体积较局部 `-O3` 版缩小 24.4%，gzip 后缩小 18.1%。

### Web 长命令连续输入

固定 476,200 个 UTF-16 码元的 `tellraw`，在末尾的 JSON 字符串内连续输入 24 个字符。测试探针只接管可取消、非组字的 `insertText`，核对浏览器选区与 CodeMirror 光标一致后，提交一次可撤销的编辑器事务。Edge 的测试事件没有提供目标区间，因此用当前原生选区核对。各成功轮次均验证插入位置、完整复制和撤销。

| Edge 条件 | 原生输入呈现 P95 | 直接提交事务呈现 P95 |
| --- | ---: | ---: |
| 常速 | 15.9、19.5 ms | 17.3、17.6、19.7 ms |
| 4 倍 CPU 降速 | 70.1、77.4 ms | 57.8、63.4 ms |

常速的一轮原生输入在准备时粘贴超时，未进入计时。其余九轮各有 24 次按键匹配到后续呈现。在降速轮次，直接提交消除了原生文本输入后的 `MutationObserver` 回调，24 次编辑期间的布局累计从 208–238 ms 增至 341–370 ms。常速呈现没有稳定收益，生产包保留 CodeMirror 的原生输入路径。原始日志和轨迹位于 `build/mise-validation/ui-jank-audit/web-beforeinput-{caret,cpu4}-*`。 [Input Events 的输入类型与目标区间](https://www.w3.org/TR/input-events-2/) · [CodeMirror DOM 事件接口](https://github.com/codemirror/view/blob/main/src/editorview.ts)

单独对现有语法装饰构建函数计时，每轮有 25 次调用，常速累计 1.0–1.1 ms，4 倍 CPU 降速累计 5.4–5.7 ms。函数只构建可见颜色区间，这项计时不包含浏览器更新节点后的排版与绘制。原始数据位于 `build/mise-validation/ui-jank-audit/web-long-typing-highlights.log`。

另用 CSS Custom Highlight 在同一条命令上绘制 624 个文本区间，移除编辑器中原有的 624 个着色 `span`。截图中编辑器内部的红色文本像素为 2,395，原版为 2,398。两轮常速累计布局从 29.0、29.7 ms 降至 6.8、7.8 ms，按键到呈现 P95 从 16.6、17.3 ms 变为 16.4、17.6 ms。4 倍 CPU 降速时，累计布局从 146.6–183.6 ms 降至 37.2–43.4 ms，按键到呈现 P95 原版为 54.3、72.6 ms，候选为 50.4、67.6 ms。八轮各有 24 次按键匹配到后续呈现，均能读回完整剪贴板内容。原始记录位于 `build/mise-validation/ui-jank-audit/web-css-highlight-cpu*`。 [CSS Custom Highlight 规范](https://www.w3.org/TR/css-highlight-api-1/)

同一候选进一步复用位置未变的 `StaticRange`，并跳过无变化的颜色组更新。常速两轮的高亮工作累计从 16.1–17.5 ms 降至 11.4–12.1 ms，4 倍 CPU 降速从 90.3–97.5 ms 降至 62.4–73.7 ms。这项工作包含创建区间和注册高亮。复用后的按键到呈现 P95，常速为 16.7、17.4 ms，同组原版为 14.8、16.5 ms。降速时复用版为 74.9、56.5 ms，同组原版为 60.4、58.7 ms。两种浏览器原生高亮方案均未获得稳定的呈现收益，现有 CodeMirror 着色方式保留。原始日志和轨迹位于 `build/mise-validation/ui-jank-audit/web-css-highlight-cache.log` 和 `web-css-highlight-reuse-cpu*`。

### Web 首次排版与长命令补全

在 Edge 可见窗口的新页面中，通过系统剪贴板粘贴约 50 万 UTF-16 码元。两轮中英文与 emoji 混排的粘贴到第二次动画帧回调为 75.0 和 63.8 ms，首次同步原生选区的 `Selection.collapse` 耗时为 38.8 和 32.6 ms。两轮纯 ASCII 对照分别为 38.6 和 40.4 ms，首次原生选区同步均为 1.5 ms。混排首次同步选区时光标落在虚拟占位节点附近，随后移到实际文本节点。预先排版同类文本本身耗时 31.2–40.4 ms，粘贴时的首次选区同步降至 2.5–4.7 ms。这项预排版仅用于定位，启动流程没有增加隐形排版。原始数据位于 `build/mise-validation/ui-jank-audit/web-codemirror-first-paste.log`。

每轮重启 Edge 158，再交错测试预排版。原版两轮从粘贴到第二次动画帧回调耗时 89.0 和 112.9 ms，首次同步原生选区耗时 38.9 和 54.1 ms。先由 Worker 使用 `OffscreenCanvas` 排版后，两项耗时分别为 72.2、62.4 ms 和 17.4、17.6 ms。Worker 内的度量和绘制耗时 54 和 86 ms，连同 Worker 启动及消息往返共 64.2 和 124.2 ms。仅提前加载本机汉字与 emoji 字体时，两种字体均加载成功。同一浏览器进程内交错对照，提前加载的两轮原生选区同步为 168.5 和 46.3 ms，对应的原版两轮为 138.5 和 28.7 ms。生产包继续按需排版。所有成功轮次均从剪贴板读回完整命令。原始数据位于 `build/mise-validation/ui-jank-audit/web-first-paste-offthread.log` 和 `web-first-paste-script-controls.log`。

同一浏览器进程中另为三种文本各建两个空白浏览器上下文，以同样的长度触发首次粘贴。首次同步原生选区在纯 ASCII 中为 1.8 和 3.1 ms，加入汉字后为 48.2 和 58.2 ms，加入 emoji 后为 23.7 和 97.3 ms。汉字与 emoji 各自都能触发此处的耗时。本轮波动较大，样本不足以给两种文本的开销排序。

在同一 Edge 可见窗口交错运行两轮整条替换和两轮局部替换。测试命令含 500,054 个 UTF-16 码元，补全在开头的 `family=playe` 后插入 `r`。四轮均验证焦点回到编辑器、完整复制保留后缀，以及撤销后原文可完整复制。

| 指标 | 整条替换 | 局部替换 |
| --- | ---: | ---: |
| Worker 响应中的文本码元 | 500,055 | 1 |
| 指针按下至编辑器 DOM 更新 | 34.8、25.6 ms | 15.1、22.4 ms |
| 指针按下至第二次动画帧回调 | 39.1、38.7 ms | 19.2、44.3 ms |

两轮局部替换均缩短了 DOM 更新，动画帧回调仍有波动。原始数据位于 `build/mise-validation/ui-jank-audit/web-completion-edit-benchmark.log`。

### Web 补全列表尺寸观察

同一生产包的补全滚动条拖动对照中，尺寸通知循环警告分别出现 4 次和 3 次，均紧邻虚拟列表的补全行尺寸回调。诊断探针将补全行回调延到下一次动画帧后，两轮均为 0 次，滚动条拖动与键盘 Home 和 End 仍能到达对应端点。延长拖动后，浏览器帧管线的流畅度标记从两轮各 6 次降至 1 次和 5 次。原版两轮各 144 个请求更新的帧全部呈现，诊断版分别呈现 148/148 和 157/158 帧。下一帧测量会推迟尺寸更新，呈现数据未显示稳定收益，生产包保留当前时序。记录及轨迹位于 `build/mise-validation/ui-jank-audit/web-scroll-observers*`。 [TanStack Virtual 的尺寸测量说明](https://tanstack.com/virtual/latest/docs/api/virtualizer#useanimationframewithresizeobserver)

继续隔离通知来源。两轮原版各出现 4 次警告，延后加入新的行观察各降至 3 次。仅停用虚拟列表占位层的尺寸观察时，两轮均为 0 次。补全行的测量会改变整个列表的高度，原先被观察的占位层处于更浅的 DOM 深度，浏览器无法在当前通知轮次再次交付该更新。 [Resize Observer 通知顺序](https://www.w3.org/TR/resize-observer/#html-processing-model-event-loop)

将滚动条的尺寸观察改为占位层内一个同尺寸的元素，该元素的 DOM 深度超过补全行。宽 800 和 390 像素各交错运行两次原版和两次候选。原版四轮各出现 4、4、2、4 次警告，候选四轮均为 0 次，每轮仍收到 52–54 次列表总高度通知。末条位置、滚动总高度和键盘 Home 与 End 均通过核对。常速拖动的实际呈现没有显示稳定增益。对照日志和轨迹位于 `build/mise-validation/ui-jank-audit/web-scroll-observer-{root,depth}*`。

生产包通过 Vue Teleport 将观察元素放入占位层，保留列表组件所需的单根视口。Edge 在两个宽度各复测两轮，警告仍均为 0，拖动阶段请求更新的 150、151、149 和 146 帧全部获得呈现反馈，其中仍有 11、11、13 和 6 帧带流畅度受影响标记。Chrome 在 390 像素宽度强制使用渐隐回退，验证了直达末条、键盘返回首条和对应渐隐状态，警告为 0。原始记录位于 `build/mise-validation/ui-jank-audit/web-scroll-extent-{verified,chrome}*`。

43 项浏览器回归通过，包括拖动、键盘导航、视口缩窄后抵达末条与滑块位置核对。完整回归运行中仍出现 5 次尺寸观察警告，分布在布局、移动视口和补全预览用例运行期间。日志位于 `build/mise-validation/ui-jank-audit/web-scroll-extent-verified-e2e.log`。

### Web 移动视口和音频预览的尺寸通知

原有浏览器用例重复两次，宽窄布局用例两次均未复现警告。两个移动视口用例及 320×280、320×568 的音频预览用例各复现两次，共 8 条警告。停用虚拟列表的视口观察后，两个移动视口用例的警告消失。单独停用列表总高度、编辑器或音频滑块的观察仍可复现。音频预览的警告与补全行的测量相关，停用行观察后警告归零，但 320×568 的第二条音频预览无法点击。上述停用方式只用于隔离。记录位于 `build/mise-validation/resize-observer-e2e/`。

以生产包和可见 Edge 交错复测。每轮运行上述四个移动视口与预览用例，原版两轮各有 3 和 4 条警告，将虚拟列表的行与视口尺寸通知都推到下一帧后，两轮均为 0。320×568 首次点击试听到首个新提交呈现，原版耗时 96.5、90.8 ms，探针为 11.8、19.5 ms。原版慢样本中，从主线程开始帧到提交耗时 11.1–13.4 ms，提交后等待呈现耗时 78.6–82.9 ms。同时，视觉视口用例第一次缩小时的呈现耗时从 6.2、13.3 ms 增至 22.7、28.5 ms。该对照使用测试音频状态和模拟视觉视口事件。原始日志与 Chromium 轨迹位于 `build/mise-validation/resize-observer-e2e/trace-{normal,defer}-*` 及相应 `*.pftrace.gz`。

再次分别延后两类通知。只延后行通知的两轮，模拟音频用例从 84.5、82.6 ms 降至 16.5、11.5 ms，并消除了音频用例的警告。只延后虚拟列表的视口通知时，键盘打开用例无警告，音频用例仍出现一条警告，首次呈现为 84.2 ms。日志与轨迹位于 `build/mise-validation/resize-observer-e2e/trace-single-*` 及相应 `*.pftrace.gz`。

改用生产包的真实音频元素和本地静音 WAV 补测 320×568 试听。在同一浏览器进程内，两版热启动的首次呈现约 17 ms。逐轮重启浏览器再交错测量，原版首次呈现为 97.3、119.1 ms，延后行通知版为 124.0、90.4 ms。冷启动四轮均通过拖动产生了 32 次媒体定位，原命令完整保留。原版每轮打开试听有一条尺寸警告，探针为 0。真实媒体路径未测得稳定呈现收益，生产包沿用现有测量时序。原始记录位于 `build/mise-validation/ui-jank-audit/web-audio-observer-{compact,cold}*`。

### Web 音频试听与进度拖动

Edge 可见窗口在宽度 1,200 和 390 像素下使用真实 `HTMLAudioElement` 播放本地提供的 20 秒静音 WAV。每轮显示 12 条补全，播放 1.6 秒后拖动进度条 32 步。原版收到 5–6 次进度更新，补全行重新执行试听状态绑定共 60–72 次。拖动阶段执行 408–432 次。候选保持同一次试听的状态对象稳定，只有对应行的播放控件订阅进度、时长和播放状态。两阶段的补全行绑定次数均降为 0，32 次媒体定位、暂停和原命令均通过验证。 [Vue 浅响应式状态](https://vuejs.org/api/reactivity-advanced.html#shallowreactive)

常速交错对照中，拖动阶段 Chromium 标记的流畅度受影响帧，宽视口原版为 7、13，候选为 10、13。窄视口原版为 13、16，候选为 13、4。样本没有显示稳定的全流程帧差异。按正式构建流程生成的新版在两个宽度各复测两轮，四轮的补全行绑定次数均为 0。每轮收到 5–6 次进度更新，完成 32 次媒体定位，原命令完整保留。原始日志和轨迹位于 `build/mise-validation/ui-jank-audit/web-audio-preview-*` 与 `web-audio-published-*`。

### Web 内核重试与资源包切换

Edge 可见窗口在宽度 1,200 和 390 像素下各测两轮。每轮先用本地 HTTP 503 模拟首次 Wasm 加载失败，恢复响应后点击重试。指针按下到 Worker 成功应答为 42.4–81.0 ms。首次切到测试版资源包时给网络响应加 120 ms 固定延迟，Worker 应答为 156.0–161.1 ms，首次新提交在 12.5–13.5 ms 呈现。切回缓存分支时 Worker 应答为 13.1–22.6 ms。两份资源包每轮各请求一次，热切换后通过菜单的选中状态核对实际分支。

重试后的首次新提交在三轮于 5.4–6.3 ms 呈现，一轮为 155.5 ms。慢轮的主线程开始帧到提交为 3.9 ms，合成帧提交到显示等待 149.4 ms。16 个 Worker 响应窗口内均未观测到报告阈值为 50 ms 的页面长任务。原始日志和轨迹位于 `build/mise-validation/ui-jank-audit/web-branch-switch*`。

### 文档站首屏和更新日志

文档站当前未启用搜索。更新日志的 Markdown 渲染组件原先由主题全局注册，现在仅由更新日志页导入。两次 VitePress 生产构建中，公共主题 JavaScript 从 163,659 字节减少到 64,341 字节，gzip 从 59,673 字节降至 18,692 字节。实际 Edge 新上下文请求中，首页 JavaScript 压缩响应体合计从 106,293 字节降至 65,314 字节，减少 38.6%。直接打开更新日志的对应合计为 107,593 和 107,812 字节。 [VitePress 的页面内组件导入](https://vitepress.dev/guide/using-vue#importing-in-markdown)

每种条件交错测量并反转顺序，固定相同生产资源和 gzip 服务。桌面本地网络的首页 FCP 原版为 560、216、196、176 ms，改动版为 188、180、508、208 ms。宽 390 像素、80 ms 模拟网络延迟、4 Mbit/s 下载和 4 倍 CPU 降速时，原版为 1,204、792、820、784 ms，改动版为 824、816、1,180、724 ms。两种条件下，每个浏览器进程的首轮明显偏慢。传输体积收益可重复，FCP 尚未显示稳定改善。选取四轮桌面轨迹，进入文档前最长布局片段仍为 47.9–56.1 ms。

桌面从首页进入文档，再通过侧栏打开更新日志。窄屏分别验证直接打开更新日志，以及直接打开文档后展开侧栏进入更新日志。两版均能在模拟首次请求失败后完成重试并渲染全部 250 节内容，无页面脚本异常。轨迹与请求数据位于 `build/mise-validation/ui-jank-audit/docs-page-split-*.pftrace.gz`、`docs-page-split-verified.log` 和 `docs-page-split-reverse.log`。

## 2026-11-18 长命令单行滚动

在同一台 M098FE 上重跑 `longCommandScroll`。每组先预热 3 次，再测量 5 次，使用相同的 4,927 字符命令、已开启的语法高亮和独立 R8 性能包。CPU 耗时使用 Macrobenchmark 的 `frameDurationCpuMs`，包含 UI 线程与 RenderThread；超时比例以 FrameTimeline 的实际期限计算。

| 实现 | 帧数 | CPU P50 | CPU P95 | CPU P99 | 超时 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 已开启高亮的基线 | 2,642 | 10.372 ms | 27.196 ms | 68.944 ms | 53.44% |
| 保留 Foundation 组合注释和选区绘制的字形缓存 | 2,378 | 10.632 ms | 23.475 ms | 28.705 ms | 55.85% |
| 光标离开视口时跳过整个原生绘制（已撤回） | 2,191 | 16.243 ms | 26.723 ms | 34.928 ms | 74.90% |
| 字形缓存加 Foundation 光标矩形缓存 | 3,153 | 9.109 ms | 21.092 ms | 25.328 ms | 35.43% |
| 在字形缓存路径跳过原生文字绘制（已撤回） | 3,108 | 8.664 ms | 21.059 ms | 25.092 ms | 36.07% |
| 分块查询视口并加速 Foundation 文本比较 | 3,268 | 8.711 ms | 20.663 ms | 22.815 ms | 35.01% |
| 在分块与文本比较优化上跳过透明文字提交（已撤回） | 3,254 | 8.590 ms | 20.717 ms | 22.851 ms | 36.14% |

方法采样发现 Foundation 在滚动期间重复查询同一排版和偏移的光标位置，并逐字符比较相同的不可变文本。分块视口查询在共享回归中将模拟滚动的字宽查询从 2,135 次降至 154 次。真机的像素回归、滚动与样式更新、等长文字替换、原生组合下划线和输入连接连续性均通过。

分块查询版本的首轮 Perfetto 轨迹中，达到 18 ms 的 48 个绘制片段平均耗时 19.40 ms，其中主线程已获调度的执行时间约 18.99 ms。去掉透明文字提交之后，P95 与超时比例均未改善，因此保留分块查询和文本比较版本。与已开启高亮的基线相比，完整帧 CPU P95 降低 24.0%，仍高于 5 ms。各轮 JSON、日志与轨迹位于本机 `build/performance/highlight-scroll-32-v9-native-annotations/` 至 `highlight-scroll-32-v14-paint-mask/`。

### 原生 Canvas 补测

在同一条长命令上进行两次 12 秒的 Simpleperf 采样。透明文字提交改到 Android Canvas 入口过滤后，`Canvas::drawText` 及其下游字形排版在进程采样中的占比由 54.86% 降到 1.41%。这两份记录保存在本机 `build/performance/v13-native-report.txt` 和 `v15-native-report.txt`，用于定位原生绘制热点。

| 实现 | 帧数 | CPU P50 | CPU P95 | CPU P99 | 超时 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 在 Canvas 入口跳过标记的透明文字 | 2,644 | 9.035 ms | 24.374 ms | 28.078 ms | 40.81% |
| 移除诊断代码后的 Canvas 版本 | 2,816 | 8.603 ms | 23.239 ms | 28.003 ms | 40.63% |
| 按正文内容保留图层路径并过滤透明文字提交 | 2,730 | 1.971 ms | 3.941 ms | 12.672 ms | 1.90% |

两版在相同的长命令滚动基准中均高于 20.663 ms 基线。清理后的版本通过高亮像素、关闭高亮后的普通文字像素、选区以及原生输入法下划线和输入连接连续性检查。完整报告位于本机 `build/performance/highlight-scroll-32-v15-native-canvas/` 和 `highlight-scroll-32-v16-final-canvas/`。

保留版本按正文内容判断是否可以复用高亮图层，避免选区或组合注释更新产生的新文本快照使透明前景和有色图层切换。滚动基准在计时前确认命令进入高亮图层路径。五次测量各自的 CPU P95 为 3.55、4.01、4.19、3.89 和 3.76 ms。合计 52 帧超过实际期限，整帧 CPU P95 达到 5 ms 目标。三项 Android 编辑器回归、132 项共享 UI 测试和 99 项 Windows 测试通过。报告位于本机 `build/performance/highlight-scroll-32-v17-stable-mask/`。

同一测试运行器复测先前 20.663 ms 的 APK 时，准备阶段在 15 秒内等不到 `command-glyph-cache`，采样于计时前停止。两版在新版就绪条件下没有可配对的耗时数据，20.663 ms 保留为旧测试流程下的历史值。失败日志位于本机 `build/performance/highlight-scroll-32-v13-readiness-control/`。手机已恢复为通过测量的优化版本，息屏设置恢复为 600,000 ms。

## 2026-11-16 长命令高亮补测

### 当日性能候选

针对约 27 ms 的完整帧 P95，补充了 ART 方法采样。采样中的原生字宽查询约 1.11 s 来自视口命中路径；该结果用于定位热点，不作为无采样开销的性能成绩。

纯左向字符位置缓存按底层字形布局复用后，5 次完整测量（`build/performance/highlight-scroll-32-v6b-paragraph-cache/`）共 2,474 帧，CPU P50 / P95 / P99 为 10.659 / 28.113 / 34.850 ms，overrun P99 为 +29.374 ms，超时 50.44%。它降低了尾部峰值，但没有解决 P95。

首个字形显示列表缓存候选仍在选择或组合输入时回退原生绘制，5 次测量（`build/performance/highlight-scroll-32-v7-glyph-cache/`）共 2,549 帧，CPU P50 / P95 / P99 为 10.607 / 26.751 / 34.958 ms，超时 52.77%；不足以认定有效提升。其 Android 像素、字号、主题和原生组合输入连接回归通过。缓存层默认空裁剪轮廓曾造成文字缺失，已通过真实像素回归发现并改为宿主视口裁剪。

当日的候选进一步保留 Foundation 的组合注释和选区绘制顺序，使选择与组合输入也能复用字形缓存。该候选当日通过共享测试和 Windows 的 6 项编辑器回归，Android 真机结果见 2026-11-18 记录。手机临时息屏设置已恢复为原来的 600,000 ms。

高亮默认阈值由 4,000 调整为 400,000 字符，设置上限由 100,000 调整为 10,000,000。已有阈值通过版本化迁移放大 100 倍（0 保持关闭），以后重新启动不会再次放大。实际 JNI 测试验证了超过 40,000 字符的命令仍返回覆盖全文的颜色 token；共享测试覆盖旧设置迁移、迁移后的用户修改和严格小于阈值的启用边界。

同一台 M098FE 的软件绘制对照使用 19,000 字符、相同字体和可见颜色，每组预热 8 次，交替顺序采样 31 次。参考窗口产生 160 个样式区间，当前视口窗口产生 20 个；绘制中位数从 8.588 ms 降到 2.284 ms，约 3.76 倍，P95 从 11.269 ms 降到 2.441 ms。这只测量文本绘制，不代表完整帧耗时，也不能与旧 Android 10 手机的 16 ms 直接比较。

启用真实高亮后的 `longCommandScroll` 使用独立 fixture `offline-2000-long-highlight-v1`，准备阶段检查高亮开关和实际长度阈值。5 次测量共 2,642 帧，CPU P50 / P95 / P99 分别为 10.372 / 27.196 / 68.944 ms，overrun P99 为 +73.179 ms，超时 1,412 帧（53.44%）。原始证据位于本机 `build/performance/highlight-scroll-32-v2-enabled/`。完整滚动场景仍需优化，不能据文本绘制提升宣称无掉帧。

更早的 `highlight-scroll-32-v1` 超过旧阈值、实际未开启高亮，不作为高亮性能基线。额外图层候选在解锁后完成 5 次测量，共 2,637 帧，CPU P50 / P95 / P99 为 10.569 / 27.059 / 70.478 ms，overrun P99 为 +74.545 ms，超时 1,360 帧（51.57%）。它没有显示稳定的帧耗时收益，已撤回；证据位于 `build/performance/highlight-scroll-32-v4-layer-awake/`。

最终保留版本在同一手机通过长命令编辑器测试，覆盖滚动视口颜色、深浅主题、输入法会话连续性、Unicode 输入撤销和切换多行模式。额外图层未进入交付 APK；手机息屏时间及常亮设置均已恢复到测试前的值。

已建立可重复测量与回归基线，尚未达到所有交互零超时帧。以下是本次测得的结果，不能推广为所有设备或所有功能的流畅度保证。

## 测量条件和证据

- M098FE / songyuan，Android 17 API 37；固件和 CPU / ART 信息保存在数值基线中。
- 独立 `.benchmark` 包，R8 release 配置，真实共享界面、Repository、JNI，离线 HTTP fixture `offline-2000-v2`，2000 条命令、详情响应延迟 80 ms；不包含 Umeng 的成本。
- 动画保持启用，系统刷新率设置均为 `null`，以 FrameTimeline 的实际 deadline 判断超时；不能推断为固定 60 / 120 Hz。
- 默认计时关闭 JankStats JSONL 采集，交互开启 Compose SDK tracing；每项重复 5 次。同一设备上的不同轮次仍有调度噪声。
- 全部四项测试通过的版本化基线：[M098FE-api37-profile-v2.json](../performance/baselines/M098FE-api37-profile-v2.json)。原始 JSON、日志及 Perfetto 位于本机 `build/performance/verified-profile/`，不提交大体积 trace。

## 保留的优化

实际采集的 Baseline Profile 有 30,808 条规则，其中 3,891 条属于应用。已过滤 fixture、MockEngine 和 tracing 工具自身，验证合并规则包含应用代码，并检查 APK 内编译产物。来源及哈希见 [profile-capture.json](../performance/profile-capture.json)。独立 Startup Profile 捕获返回空结果，因此没有提供该文件；完整 Baseline Profile 已包含首页启动路径。

同一目标和运行器 APK 的冷启动对照（各 5 次，首次显示与完整显示数值相同）：

| 编译模式 | 启动 P50 | 启动 P95 |
| --- | ---: | ---: |
| None，未预编译 | 195.49 ms | 207.15 ms |
| Partial，强制使用打包 Profile | 171.72 ms | 179.05 ms |

本次中位数降低 23.78 ms，约 12.2%。未预编译的原始证据在 `build/performance/uncompiled-class/`，数值已保存到 [startup-uncompiled-v2.json](../performance/baselines/M098FE-api37-startup-uncompiled-v2.json)。两轮 `run.json` 的 APK SHA256 相同；这是一组有限次数的对照，不是统计显著性证明。该差异体现同一 APK 在两种 ART 编译状态下的表现，不能作为新增 Profile 相对原版的净收益；后者需要原有规则与新增规则在相同编译条件下另行对照。安装时也可能已完成 Profile 引导的 ART 预编译，不能把 None 模式直接等同于所有用户的正常安装状态。

增加了 `ReportDrawnWhen`，让启动测量等待既有设置 / 背景恢复门槛。它报告首页初始内容准备，不代表深链接或远端业务数据全部加载。

## 当前交互基线与剩余问题

负 overrun 表示在帧期限前完成，正值表示超时。超时比例统计测试实际产生的帧，不是用户会话时间占比。

| 场景 | 采样帧 | CPU P99 | overrun P99 | 超时帧比例 |
| --- | ---: | ---: | ---: | ---: |
| 设置进入、滚动、返回 | 1196 | 8.50 ms | -3.73 ms | 6/1196，0.50% |
| 命令全文替换 8 次 | 914 | 12.17 ms | +3.32 ms | 22/914，2.41% |
| 命令库展开、滚动、返回 | 1398 | 10.42 ms | +1.40 ms | 17/1398，1.22% |

设置达到交互 P99 deadline 目标，但仍有偶发超时。命令和命令库未达该目标，`--require-p99-deadline` 应失败，不能为了通过门禁上调成“无掉帧”。冷启动只有约两帧 / 次，不套用交互 P99 目标。

诊断 trace 中，命令库一个约 20.30 ms 的 UI 帧包含约 12.62 ms 的 measure/layout，后续应优先缩小首屏布局和文本测量成本。命令编辑一个约 16.65 ms 的帧涉及选择光标 Popup 的创建、重布局和 Binder 调用；这只能证明该帧的热点，不能认定所有输入超时均由弹窗或解析导致。保留文本选择、IME、返回动画行为，不用删除功能掩盖耗时。FrameTimeline 的 Buffer Stuffing / SurfaceFlinger 等异常也保留在 SQL 输出中。

## 已测量并撤回的尝试

- 后台文本预测量没有稳定收益，命令库 P99 overrun 从约 -0.41 ms 增至 +1.50 ms，已撤回。这组早期诊断的采集条件与最终基线不同，不能用于推断 Profile 的收益。
- 官方 LazyLayoutCacheWindow（前方半屏、后方 0.2 屏）候选重复 5 次，命令库 P99 overrun 为 +2.81 ms、超时 25/1467（1.70%），比最终基线 +1.40 ms、1.22% 更差，已撤回。证据在 `build/performance/cache-window/`。单轮结果不足以证明普遍有害，但不足以支持保留该优化。

本轮自动化没有覆盖逐字符输入及所有命令前缀、IME 提交、EasyWindow 悬浮窗、真实网络和 Windows。逐帧采集有队列、单会话和保留文件上限；缺失、丢样、截断会明确标记，不能视为零掉帧。后续可在相同条件下追加这些 journey，再按 trace 热点逐项优化。

## 最终验证

撤回试验后重新构建的性能 APK SHA256 为 `4c943a4c18ca1d75e75e1eab285ad5f6038688ce7eb0dcef4ffb118727f52bf0`，与通过全部四项测试的 APK 完全相同。正式版及性能 APK 的 Compose 共享资源均校验通过，编译后的 Profile 分别为 12,985 和 12,856 字节。正式版运行时没有 MockEngine、Macrobenchmark 或 Perfetto 测试二进制。

Android release / benchmarkRelease 构建、Lint、共享 UI JVM 测试及 Windows 编译通过；11 项性能脚本测试、26 项架构测试、源码架构与 GPL header 检查通过。Android / Windows 解析依赖及现有 Windows 分发目录没有 Material。Windows 此次验证是构建和依赖检查，没有测量其帧呈现性能。
