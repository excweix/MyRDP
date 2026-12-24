# 更新记录 / Changelog

## 0.2.12

- **fix**: 修复连接过程中最小化主窗口、连接成功后还原时主窗口缩成一条标题栏（约 160×28）且远程画面弹出窗停留在旧位置导致画面与主窗口分离的问题。最小化时 Windows 以图标尺寸触发 `WM_SIZE`，ExDUIR 会把画布与内部尺寸改成该尺寸；还原时 `UpdateLayeredWindow` 又以过期尺寸回写主窗口，使主窗口被缩到图标大小、远程画面无法重新对齐。现在最小化时拦截该 `WM_SIZE`（保留上次正常尺寸并隐藏远程画面），还原瞬间若仍是图标尺寸则按缓存的正常尺寸恢复，再由正常尺寸的 `WM_SIZE` 同步远程画面几何；窗口最小尺寸统一为常量 `kMinWindowWidth`/`kMinWindowHeight`。

## 0.2.11

- **fix**: 24 位画面持续撕裂的根因是 FreeRDP 传统 `BITMAP_UPDATE` 条带路径没有可靠帧边界，无论怎样延长合并窗口或改传输方式都无法稳定消除半帧上屏；而 32 位 GFX 无损通道有明确帧同步且实测无撕裂。现把「平衡」档切换到 32 位无损 GFX（ClearCodec + tile cache），保留 60 FPS 上限、关闭窗口动画与桌面合成等全部省流量设置；「自定义」档仍可手动选择 16 / 24 / 32 位，需要无撕裂时请选 32 位。

## 0.2.10

- **fix**: 修复 0.2.9 在 24 位「平衡」档撕裂加剧、延迟变大、流量持续跑的问题。16/24 位传统位图会话强制走可靠有序的 TCP：UDP 多传输不保证按序与重传，大块 RDP6 位图条带一旦丢包或乱序就会留下半帧矩形，并触发服务端反复刷新导致流量一直占用；现在仅 32 位 GFX 会话在用户开启 UDP 时使用多传输（`connected` 日志新增 `udp` 字段便于核对）。
- **fix**: 回退 0.2.9 过长的合并等待，避免连续更新时把不同逻辑帧的条带混在同一帧里上屏：帧标记等待上限 250→50 ms（与超时保护一致），16/24 位更新波 16 ms 静默 / 96 ms 上限 → 6 ms 静默 / 16 ms 上限，已就绪条带一次性消费 64 次 / 96 ms → 8 次 / 16 ms，恢复接近 60 Hz 的低延迟上屏节奏；本地点击与按键回显仍即时发布。

## 0.2.9

- **fix**: 按实际会话日志（`freerdp.log`）确认 0.2.8 的「无损 RGB」只关闭了 H.264/HEVC，服务器仍在约一半的表面更新中使用有损 YCoCg Progressive 编码（`gfx.codec id=0x0009`），浅色中性区域因此继续出现 `#EBEBFB` / `#F8F4FF` 块状粉色色偏。现通过运行库补丁将无损模式的 GFX 能力集限制在 v8 / v8.1 并强制 `RDPGFX_CAPS_FLAG_THINCLIENT`（MS-RDPEGFX 2.2.3.1 规定服务端必须改用基线 RemoteFX 编码，不得使用 Progressive 有损编码），并将 `FreeRDP_GfxProgressive` 作为无损/有损切换开关；连接日志新增 `prog` 字段便于核对。
- **fix**: 继续加固 16/24 位画面撕裂：帧标记（`SURFACECMD_FRAMEACTION_BEGIN/END`）等待上限由 80 ms 提到 250 ms，传统位图更新波合并窗口由 12 ms 静默 / 48 ms 上限扩大到 16 ms 静默 / 96 ms 上限，已就绪条带一次性消费上限提高到 64 次 / 96 ms；新增限频 `frame.wave` 诊断日志便于核对慢帧是否仍在波中上屏。

## 0.2.8

- **fix**: 修复 32 位会话浅色区域出现块状粉色色偏：32 位 GFX 默认改为像素级无损 RGB（ClearCodec / Planar / Uncompressed），彻底关闭有损 H.264 / HEVC / AVC444 / HEVC444 视频编码及 Media Foundation 4:2:0 色度下采样路径；设置页「视频编码」新增「无损 RGB」默认选项，需要低带宽时仍可手动切换 H.264 / 优先 H.265，连接日志新增 `h264` / `lossless` 字段便于核对实际协商结果。
- **fix**: 修复 24 位（及 16 位）画面刷新撕裂：传统位图更新的多条带合并窗口由 6 ms 静默 / 16 ms 上限扩大到 12 ms 静默 / 48 ms 上限，帧标记超时保护由 50 ms 提到 80 ms，已就绪 `BITMAP_UPDATE` 条带一次性消费上限由 8 次 / 12 ms 提高到 32 次 / 48 ms，避免同一逻辑帧的条带被拆成半帧上屏；本地点击与按键回显仍即时发布。

## 0.2.7

- **fix**: 按需求恢复证书自动放行：服务器证书不受信任或指纹变化时不再弹出确认框，直接继续连接；其余 0.2.6 的连接安全、输入并发、卡键、配置持久化、字体泄漏与运行库补丁修复保留。

## 0.2.6

- **fix**: 连接安全加固：共享目录检查改为在工作线程完成后按设备内容重新定位，避免检查期间删除/调整设备导致下标漂移把一台设备的账号密码发往另一台主机；服务器证书不再无条件放行，未受信任或指纹变化的证书在连接前弹窗核对 SHA-256 指纹（仅本次连接信任）。
- **fix**: 输入并发与卡键修复：工作线程与异步动态通道（GFX 解码）线程的输入发送统一串行化并保持 FIFO 顺序，硬件解码等待期间在解码线程上也能泵出已排队输入；窗口失焦、切换会话或退出时释放已转发到远端的键盘按键与鼠标按键，`RegisterHotKey` 触发截图时同样释放已按下的修饰键。
- **fix**: 配置持久化加固：`devices.dat`、`settings.ini` 等改为同目录临时文件落盘后原子替换；DPAPI 解密失败时保留原密文，不再在下次保存时把密码清空；退出时清零内存中的明文密码与哈希。
- **fix**: 修复 ExDUIR `pfnDefaultFreeFont` 的 `IsBadReadPtr` 判断写反导致字体对象从不释放的问题。
- **fix**: USB HID 代理修正 Report ID 长度换算（Windows 报告长度始终含 1 字节 Report ID，无 ID 设备的 USB 裸报告少 1 字节，有 ID 设备不扣减），修正合成 HID 报告描述符的填充长度；修正 `DriveSend` 分块超过单包容量时可能死循环的边界；串口 shim 对不支持的 IOCTL 如实返回失败而非谎报成功；`tools/build_video.py` 改为先应用运行库补丁再编译，保证干净构建的运行库包含全部补丁。

## 0.2.5

- **fix**: 进一步解决 24 位（及 16 位）画面刷新撕裂：在无 GFX 帧边界标记的 16/24 位会话中引入自适应脏矩形合并窗口（距上一条更新 `< 6 ms` 且总计 `< 16 ms` 时继续合并条带，静默或达到单帧周期立即统一上屏；本地点击/按键回显仍立即发布），避免跨毫秒到达的 `BITMAP_UPDATE` 条带被拆成半帧绘制。
- **fix**: 修复「省流量」模式仍显示远程桌面壁纸背景的问题：关闭 `DataSaver` 下的 `NetworkAutoDetect`（Windows 在开启 `RNS_UD_CS_SUPPORT_NETCHAR_AUTODETECT` 时会自行覆盖 `PERF_DISABLE_WALLPAPER`），让服务端严格遵循 `PERF_DISABLE_WALLPAPER` 与 `CONNECTION_TYPE_BROADBAND_LOW`。

## 0.2.4

- **fix**: 修复 24 位和 16 位会话的画面刷新锯齿/撕裂问题：接管 `SurfaceFrameMarker` 帧边界回调，处于 `SURFACECMD_FRAMEACTION_BEGIN`..`END`（50 ms 超时保护）期间合并区域伤害、不提前发布半帧快照，同时在无 GFX 帧标记时同波连续消费已就绪的 `BITMAP_UPDATE` 条带再统一上屏，保持鼠标跟手且消除条带锯齿。
- **fix**: 修复 32 位「清晰」（极致高清）档浅色纯色边缘偏粉问题（实测 `#F8F4FF` 淡粉紫块）：在 `Sharp` 模式下关闭有损 YUV 视频编码（`H.264` / `AVC444` / `HEVC`），改走像素级无损 RGB GFX（`ClearCodec` / `Planar` / `Uncompressed`），用更高带宽换取绝对零色偏、锐利文字和更低解码延迟；「自定义」32 位仍保留 H.264 / H.265 视频解码选项。

## 0.2.3

- **fix**: 进一步排查并加固 24 位和 32 位会话粉红色块问题：显式关闭 `RemoteFxImageCodec`（非手动 RemoteFX 模式）、`GfxCodecAV1` 与 `GfxCodecAV2`，避免回退到未验证的块/视频编码；在连接日志 `connected` 与传统更新路径 `legacy.codec` 中记录实际协商的色深、图形模式、GFX/RFX/NSC/AVC444/HEVC/硬解状态及收到的位图编码 ID，便于在真实远端环境精确定位。
- **perf**: 拉开画质与带宽档位并优化跟手度：
  - 「清晰」（高清）升级为极致低延迟配置：32 位色、`120 FPS` 上限 / `30 FPS` 下限、完整 4:4:4 色度、`ConnectionType=LAN` 且关闭自动降级、`FrameAcknowledge=4`、禁用 `GfxSmallCache` 使用完整缓存。
  - 「平衡」保持 24 位无损与 `60 FPS` 上限，启用 `preferAvc420`（GFX 时优先省流），`FrameAcknowledge=2`。
  - 「省流量」保持 16 位色、关闭桌面特效、`ConnectionType=BROADBAND_LOW`、`GfxThinClient=true`、`FrameAcknowledge=1` 避免排队膨胀，并将帧率上限从 15 FPS 提升到 `30 FPS`（下限 10 FPS），大幅改善鼠标移动与拖拽跟手度。
  - 所有连接 socket 显式开启 `TCP_NODELAY`，接收/发送缓冲区扩至 `4 MiB` / `1 MiB`，降低键鼠与 FrameAck PDU 延迟。

## 0.2.2

- 处理 24 位和 32 位会话中局部方块偏粉的问题。普通位图更新关闭动态色彩降精度和色度抽样，自动模式不再回退到经典 RemoteFX。保留手动选择 RemoteFX 和 32 位 GFX 视频解码。

## 0.2.1

- **fix**: 画质「平衡」改回 24 位色深（保留壁纸、关闭桌面合成与窗口动画、保留字体平滑，帧率上限保持 60 FPS）；默认 `RdpDisplayOptions` 色深同步回到 24 位。Restore Balanced preset to 24 bpp with desktop composition disabled and 60 FPS ceiling.
- **fix**: 浅粉色方形色块：修复 16/24 位会话 `SupportGraphicsPipeline` 仍为 true 的矛盾——此前虽关闭 NSCodec/H.264，却仍加载 `rdpgfx` 通道，迫使服务端退回 Progressive/ClearCodec 块状编码；现在非 32 位会话彻底退出 GFX、不加载 `rdpgfx`（QoE 同步仅在 GFX 生效），自动/GFX 档在 16/24 位真正走无损 RDP6 位图；同时关闭 `GfxCodecAVCMM`（AVC Mixed），避免服务端把 Progressive/ClearCodec 混合块混进 H.264 帧内产生方块色差。Truly exit GFX and unload rdpgfx for non-32-bpp sessions, and disable AVC mixed mode to prevent mixed block codecs inside H.264 frames.
- **feat**: 设置界面重新整理为固定 2×2 对齐卡片网格（连接与共享、显示与输入），删除「性能指标」卡片；当前管道/登录方式不适用的控件（非密码登录的安全协议、非自动/GFX 管道的 QoE、视频解码与视频编码）改为常驻显示并置灰禁用（灰底灰字、不可点击），不再隐藏或切换文案导致版面跳动；禁用状态下动作处理层也拒绝触发。Fixed 2x2 settings grid, remove performance-metrics card, and disable (gray out, no hotspot) inapplicable controls instead of hiding them.
- **chore**: 建立单一版本源 `src/AppVersion.h` 并补齐 EXE `VS_VERSION_INFO` 版本资源（FileVersion/ProductVersion 与界面「关于」页一致），约定每次更新递增版本并记录 CHANGELOG。Single-source app version driving both UI and EXE version resources.

## Unreleased

- **perf**: 流畅度与点击回显对齐微软客户端：默认「平衡」档本地帧率上限由 30 FPS 提高到 60 FPS（仍关闭窗口动画），消除拖动、滚动和视频时相对 mstsc/SimpleRemote 的明显掉帧；本地按下按键、鼠标按键或滚轮后，下一个画面快照可通过 `SnapshotPacer::Expedite()` 立即取得一个令牌上屏，点击/打字的结果不再排在帧节流槽位之后等待（每次最多提前一帧，稳态平均帧率仍收敛到上限）；GFX 每条 SurfaceCommand 解码前先泵出已排队的本地输入，一帧多个 SurfaceCommand 的 PDUs 批量下发时点击也不必等整批解码完成。Raise the Balanced preset to 60 FPS, let the screen echo of local input bypass the frame pacing slot once, and flush queued input before every GFX surface command so a click never waits behind a multi-frame decode burst.
- **fix**: 色彩保真：16/24 位会话不再启用有损的 NSCodec（其最低色度损失等级仍为有损 YUV，文字与浅色背景会出现色块和色偏）及 BitmapCache V3，改为与微软客户端一致的无损 RDP6 位图路径；「优先 H.265」时同时启用 `GfxCodecHEVC444`，解码器与服务器支持时协商 HEVC 4:4:4 全色度，避免只有 4:2:0 的视频色度抽样把文字边缘和纯色区域染花。Drop lossy NSCodec for 16/24 bpp sessions (lossless RDP6 bitmaps instead) and offer HEVC 4:4:4 alongside HEVC when H.265 is preferred.

- **perf**: 视频画质与编码协商修正：「平衡」档由 24bpp/关桌面合成改为 32bpp/保留壁纸与桌面合成（关动画），32bpp 才能进入 GFX H.264；默认允许 AVC444/AVC444v2 保持文字 4:4:4 色度，省流量档 `preferAvc420=true` 时客户端不广告 RDPGFX v10+ caps（只保留 ≤8.1 并加 `allowedCodecs` 保险），保证服务端确认 AVC420 而不是客户端拒收的 AVC444；修复 `Gfx` 开关与 `preferAvc420` 误耦合、关闭桌面合成时连带 `DisableThemes=true` 把远端主题退成经典灰底的问题，并让 `NetworkAutoDetect` 与壁纸开关解耦。Improve video fidelity: 32 bpp Balanced preset enables GFX H.264 with default AVC444 for 4:4:4 text, DataSaver advertises only v8.1 caps for clean AVC420-only negotiation, and DisableThemes is decoupled from desktop composition.

- **perf**: 低延时输入与帧投递：新增 `freerdp_input_send_batched` 运行库接口把键鼠/同步/Unicode 按原 FIFO 顺序批量打包成 Fast-Path（每 PDU ≤15 条）或 Slow-Path（每 PDU ≤32 条）多事件 PDU 一次 `transport_write`；修复 `PumpPointerInput` 只泵鼠标并把键盘压回队首导致的 Ctrl/Shift+点击与粘贴乱序，硬件解码 60 ms 出图等待期间也能安全泵出全类型输入且保持顺序；相邻纯移动才合并、绝不跨按键/点击合并，旧运行库自动回退逐条发送。输入批量发送时 Ctrl+V / Shift+Insert 等待远端剪贴板数据的期限由 500 ms 降至 200 ms，等待之前的前缀事件立即先发出，本地剪贴板探测抢锁失败不再误判未就绪而推迟按键。Batch input events into multi-event Fast-Path / Slow-Path PDUs in strict FIFO order, coalesce only adjacent pure pointer moves, and cap paste-data stalls at 200 ms without holding back already-ready input.

- **perf**: 画面节流与上屏延迟：固定相位 `due` 节流改为令牌桶（容量 2）帧节流器 `SnapshotPacer`——空闲/恢复前台立即连发两帧、稳态收敛到目标 FPS，解码提前完成不再空睡剩余固定相位时间；远程画面窗口收到原生帧消息且可见时立即 `UpdateWindow` 绘制，减少 WM_PAINT 消息合并/排队延迟；连接 socket 设置 `SO_RCVBUF=2 MiB` / `SO_SNDBUF=512 KiB` 吸收突发视频帧。Replace fixed-phase frame throttling with a token-bucket pacer, paint visible native frames immediately on arrival and enlarge TCP socket buffers for bursty H.264/AVC444 traffic.

- **fix**: USB HID 透传与轮询修复：修正 Windows HID 缓冲首字节 Report ID（无 ID 设备为 dummy `0x00`）与 USB 裸报告不对齐导致每个上行报告错位 1 字节、SET_REPORT/GET_REPORT 长度校验失败的问题；OUT 传输改用中断 OUT 管道 `WriteFile`（OVERLAPPED + 1 秒超时取消）而非控制管道 `HidD_SetOutputReport`；SET_REPORT / SET_IDLE / 标准类请求成功时按 libusb 语义返回数据阶段字节数 `length` 而不是 `0`（返回 0 会让远端 URB 认为 0 字节已发）；libusb 事件轮询空闲超时由 0.5 ms（约 2000 次/秒忙转烧核抢视频解码）调到 50 ms，有 USB I/O 立即唤醒。Fix HID Report ID byte alignment, interrupt OUT pipe writes, HID control transfer byte-count returns and URBDRC 0.5 ms busy-poll CPU burn.

- **fix**: 串口重定向参数真实生效：原 Win32 shim 用 `IOCTL_SERIAL_*` 直接 `DeviceIoControl`（在 `FILE_FLAG_OVERLAPPED` 句柄上传 NULL `lpOverlapped`），而 `usbser.sys`/CH340/CP210x/FTDI 多不支持这些控制码，失败后 shim 直接假返回 TRUE，导致远端设置的波特率、数据位/停止位/校验位、超时和流控全部被静默忽略。现改为优先用 Win32 `DCB`/`SetCommTimeouts`/`SetCommMask`/`PurgeComm`/`EscapeCommFunction`/`GetCommModemStatus` 映射实现，通用透传走带超时的 OVERLAPPED `DeviceIoControl` 且严格限制 `*returned <= outLength`，补齐初始超时防止空读 IRP 洪泛。Map serial IOCTLs to Win32 DCB, timeouts, modem control and status APIs with proper OVERLAPPED handling so USB serial adapters actually apply baud rate, line control and timeouts.

- **perf**: 剪贴板、文件共享与共享文件发送优化：剪贴板文件请求与目录描述（`Describe`）移出 `state.mutex` 执行，避免网络盘/慢盘读取最长 8 秒卡死切前台与最小化逻辑；`ClipboardFiles` 加内部互斥锁并跨分块复用已校验的打开文件句柄（免去每 16–64 KiB 分块重复 `CreateFile`/`GetFileInformationByHandle`，`FILE_SHARE_DELETE` 不阻止本机删除改名），异步读超时取消后等待事件完成再释放栈上 `OVERLAPPED` 消除内核写入已销毁栈内存的 UAF 风险；写入远端剪贴板后先销毁临时窗口属主再采样最终 `GetClipboardSequenceNumber`，修复远端剪贴板被本地合成格式误判回推的乒乓问题。文件传输合并窗口由 16 KiB 扩到 64 KiB 且 `VCChunkSize` 门限由 8160 放宽到 65536（原默认 16256 从不命中合并分支）：实测 1 MiB 文件响应 `transport_write` 从 656 次降到 17 次，16256B 分块 64 KiB 响应从 5 次降到 2 次，线上字节完全一致。Move slow clipboard file I/O out of the session lock, reuse verified file handles safely, fix remote-clipboard echo loops, and extend file response coalescing to 64 KiB batches across VCChunkSize <= 65536.

- **test**: 新增 `SnapshotPacer`、HID 报告映射往返与批量输入线格式验证（`tests/InputBatch.c`，挂入 `tests/run_drive_send.py` 与 `DriveSend` 一起在 MSVC 下校验线上字节完全一致），同步更新画质/剪贴板断言，并为共用真实系统剪贴板的 3 个 CTest 用例加 `RESOURCE_LOCK` 防止并发互抢。Add SnapshotPacer, HID report mapping and batch-input wire format tests, and serialize session-clipboard tests.

- **fix**: USB 控制通道关闭后恢复初始握手状态，自动重连后重新检查设备注册与通告。日志增加所选 VID/PID、监听结果和通道数。Reset the USB control handshake on close and recheck device registration after reconnect.

- **perf**: 主控发送共享目录文件时记录实际发送耗时、TCP 往返时间和重传计数。持续发送耗时偏高时按连接增大发送缓冲区，最高调至 512 KiB。修正共享读写日志中 MiB/s 的毫秒换算。Measure outgoing drive writes to the transport, grow small TCP send buffers under sustained load and correct the logged MiB/s calculation.

- **perf**: 主控向被控发送共享文件或剪贴板文件时，在 TLS/NLA 连接上合并提交同一响应的多个完整协议包，保留协商分片大小。Batch outgoing file response packets on TLS/NLA connections without changing negotiated channel fragments.

- **fix**: 共享目录打开文件时不再按预分配提示写零，预留空间与设置文件长度分开处理。保留读写失败时的系统错误，分别报告磁盘已满、文件占用和无效偏移。Protect existing bytes on open, separate allocation from EOF changes and preserve drive I/O errors.
- **perf**: RDPDR 按消息长度为常见分片写入预留缓冲区，顺序访问请求使用 Windows 预读提示。Reserve pooled buffers for common fragmented writes and use Windows sequential scan hints.

- **perf**: 移除画面聚焦时的 `WH_KEYBOARD_LL` 全局低级键盘钩子，按键改由远程画面窗口自身的 `WM_KEYDOWN`/`WM_KEYUP` 链路转发；共享文件夹的目录枚举、路径确认与连接前的文件夹存在性检查全部移到工作线程。低级钩子位于系统输入分发的同步链路上，主控端界面线程一旦在网络盘、读卡器等路径上停住，整机键盘输入（含资源管理器）都要等它超时；现在这种停顿只影响 MyRDP 自己。代价是失去本地键盘隔离：Win 键、Alt+Tab 与输入法热键会同时作用到主控机。截图热键和滚动截图改在窗口按键链路里判断，`RegisterHotKey` 注册成功时不再重复触发。Drop the global low-level keyboard hook and run folder enumeration, path confirmation and the pre-connect folder check on worker threads, so a stalled UI thread can no longer freeze system-wide input (Explorer included). Local keyboard isolation for Win / Alt+Tab / IME hotkeys is given up; the screenshot hotkey and scroll capture now live in the frame window's key handler.

- **perf**: 文件共享重定向驱动器改为按偏移直接读写，去掉每次读写 IRP 的 seek 和文件大小查询，并在连接日志输出驱动读写吞吐、耗时和在途并发统计。Use offset-based reads and writes for the redirected drive to remove per-IRP seek and size queries, and log drive throughput, busy time and in-flight concurrency.
- **fix**: 硬件解码的出图等待不再阻塞输入：等待期间回调主控端立即发出已排队的指针输入（按键与粘贴键序仍按原顺序排队），并把等待上限从 200 毫秒降到 60 毫秒，消除“显卡回读慢时鼠标突然失灵、随后跳一下”。Flush queued pointer input while the hardware decoder is still working and cut the picture wait from 200 ms to 60 ms, so a slow GPU read-back no longer freezes the cursor.
- **fix**: 输入不再被静默丢弃：队列满时先淘汰最旧的指针移动事件，按键、释放和滚轮步骤始终保留。新增诊断计数（会话线程单次处理耗时、队列积压、淘汰与丢弃数量、空闲后首次操作的往返耗时），用于区分本地线程阻塞、队列丢弃与链路空闲重启造成的迟滞。Never discard input silently: a full queue evicts the oldest pointer move so key presses, releases and wheel steps survive. Log handling time, backlog, evictions, drops and the round trip of the first action after an idle gap.
- **fix**: 连接稳定性：传输中断或 UDP 隧道失效时使用服务器重连凭据自动重连（最多 10 次），并在重连时回退到 TCP，用户取消立即中止；TCP 保活默认改为空闲 10 秒后探测、未响应时每 1 秒重试，以保持组网链路和 TCP 状态活跃；日志补充 `info`、`udp_ready` 与重连记录。Auto-reconnect on transport drops and fall back to TCP after a UDP tunnel failure; keep the connection warm with a 10 s keepalive probe retried every second.
- **fix**: 降低卡顿与延迟抖动：会话期间请求 1 ms 定时器精度，避免等待超时与解码短等待被 15.6 ms 系统粒度拉长；无绘制内容的更新（同步/调色板等）不再被当作整屏刷新。Request 1 ms timer resolution during sessions and stop repainting the full desktop for empty update batches.

- **fix**: 截图工具栏图标恢复为 AirSnip 同款矢量图标：修正 ExDUIR SVG 渲染器对 `fill="currentColor"`（解析异常）和负原点 viewBox（如 `0 -960 960 960`）的处理，工具栏不再退化为文字占位；圆角、高亮与色块尺寸对齐 AirSnip。Fix ExDUIR SVG rendering for `currentColor` fills and offset viewBoxes so the screenshot toolbar draws real icons and matches AirSnip geometry.
- **feat**: 全屏显示被控设备时截图自动捕捉远程桌面内的窗口（按远程画面识别窗口边界并可滚轮逐级切换），截屏前收起本机全屏浮出侧栏，完成后把焦点还给远程画面。In fullscreen remote sessions, screenshots capture remote windows, hide the local floating sidebar before freezing the screen, and return focus to the remote view after closing.

- **feat**: USB 透传无需安装驱动或管理员权限：列表只显示可实际透传的 WinUSB、HID（不含键鼠）和 USB 串口设备，并显示驱动类型与标识；HID 通过内嵌代理 DLL 使用 Windows HID API，串口通过 RDPDR 串口重定向共享，不再内嵌 UsbDk 安装包。Driverless USB redirection lists only passable WinUSB, HID (excluding keyboards/mice) and USB serial devices with their driver type; HID uses a bundled proxy over the Windows HID API and serial ports use RDPDR serial redirection, without embedding UsbDk.
- **feat**: 窗口模式下远程画面右、下边框由 6px 改为 3px。Reduce the windowed remote view right/bottom margin from 6px to 3px.

- **feat**: 支持多设备并发连接、全屏和窗口侧栏切换、逐台断开与最近会话恢复。后台暂停画面重绘和剪贴板同步。Keep multiple FreeRDP sessions connected, switch desktops from the sidebar and isolate background rendering and clipboard sync.

- **build**: 仅保留 FreeRDP 连接后端，增加 UPX 单文件打包和内嵌运行库自检。Keep FreeRDP as the sole backend and verify the UPX-packed executable and its embedded runtime.

- **fix**: 修复覆盖桌面上的旧 exe 后仍显示旧图标、与程序内图标不一致的问题：生成标准 ICO（小尺寸使用 32 位 BMP 图标项，仅 256 使用 PNG），程序更新后首次启动会通知外壳刷新图标缓存。Refresh stale desktop icons after replacing the executable: write standard ICO entries (BMP for small sizes, PNG for 256) and notify the shell on first launch after an update.

- **feat**: FreeRDP 支持粘贴时按需传输文件和文件夹，按设备启用麦克风，并将所选目录注册为 MyRDP 重定向驱动器。Add lazy file and folder transfer, optional microphone redirection and a named MyRDP drive.
- **perf**: 键鼠输入唤醒会话线程并复用输入队列缓冲区。Wake the session thread on input and reuse event buffers.

- **fix**: 关于、设置与设备选项按实际引擎显示，FreeRDP 接收图形模式和请求色深。Match controls to the backend and apply FreeRDP graphics and color depth settings.
- **perf**: FreeRDP 复用画面缓冲区，连续像素整帧复制。Reuse frame buffers and copy contiguous frames in one pass.

- **feat**: 打通剪贴板同步（原生 FreeRDP 会话）：连接时加载 cliprdr 静态通道，实现文本双向复制粘贴（CF_UNICODETEXT / CF_TEXT，含 ANSI/Unicode 互转与双格式写入本地剪贴板），本地复制自动推送到远程，远程复制自动拉取并写入本地剪贴板。Enable clipboard redirection in the native session: load the cliprdr channel and sync text in both directions (Unicode/ANSI).
- **feat**: 移除连接页“网络状态”勾选项，延时/网速指标固定开启（旧设备记录中的关闭值不再生效）。Remove the network-status checkbox and always show latency/speed indicators.
- **feat**: 全屏侧栏网速位置调整：折叠窄条在按钮组上方分两行居中显示全局上传/下载速度；展开后显示在“断开连接”按钮左侧，横向排列（上传在左、下载在右）且字号更大。Show global rates in the fullscreen sidebar: stacked in the collapsed strip and horizontal/larger left of the disconnect button when expanded.
- **feat**: 更换断开连接按钮图标（新增 `disconnect.svg`）；SVG 图标改为 4 倍超采样后缩回目标尺寸渲染，小尺寸（删除、断开等）更清晰；按钮图标与文字作为整体水平居中并垂直对齐。Redesign disconnect icon and supersample SVG rendering for crisp small icons; center icon and label as a group.
- **fix**: 已连接设备 1 时打开设备 2 的配置页，左侧栏不再显示全屏和关闭（断开）按钮。Hide session controls in the sidebar when viewing another device's form.
- **fix**: 侧栏删除按钮与网速指标规则统一（窗口模式、全屏展开侧栏、远程/会话/配置页等任何模式一致）：只要设备处于连接中或已连接状态，就显示它自己的延时/网速指标（尚无数据时显示 `--`）且不显示删除按钮，无论它是否当前页面上下文；未连接的设备右端始终显示删除按钮。Unify delete-button vs. network-indicator logic across all modes: a connecting/connected device always shows its own latency/speed (placeholders until data arrives) and never a delete button; disconnected devices always show the delete button.
- **feat**: 全屏侧栏设备点击规则：单击未连接设备无效（不退出全屏、不开配置页），仅可切换到已连接设备；双击直接连接该设备（保持全屏）或对当前设备弹出断开确认。In fullscreen, single-click ignores unconnected devices; double-click connects or disconnects directly.
- **feat**: 非全屏会话中远程画面尺寸超出窗口可视区时，顶部出现「抓手」按钮；开启后左键拖动平移画面（灰色四向光标，不向远程发送鼠标事件），关闭后恢复正常控制，鼠标坐标自动叠加平移偏移；进入全屏或断开时复位。Add a grab/pan button in the windowed session header when the remote frame exceeds the viewport; dragging pans the frame and normal input resumes when toggled off.
- **fix**: 全屏远程画面闪烁：主窗口延迟刷新在纯全屏会话中跳过，画面窗口改为离屏双缓冲 + `SetDIBitsToDevice` 1:1 上屏，全屏浮出覆盖层仅在其可见时显示、不再每次刷新都 `SetWindowPos(HWND_TOPMOST)`。Eliminate fullscreen flicker with double-buffered frame painting and on-demand overlay windows.
- **fix**: 键盘与输入法隔离：画面窗口聚焦时通过 `WH_KEYBOARD_LL` 低级钩子把除 Esc 外的按键仅转发给远程（并关闭本机 IME 上下文、屏蔽 `WM_IME_*`），Win 键、输入法热键、Alt+Tab 不再作用于主控机。Isolate local keyboard/IME while the remote view has focus.（该低级钩子已由本节顶部条目移除）
- **feat**: 侧栏设备条网络指标：信号/传输图标 + 10px 文本右对齐，延迟按阈值绿/琥珀/红，网速固定主色；两行按「图标列 / 数值列 / 单位列」分别居中对齐；图标加入内嵌资源。Styled sidebar latency/speed indicators with column-aligned icon/value/unit.
- **feat**: 删除按钮与网络指标互斥（有指标时不显示）；未连接时设备条删除按钮常驻，连接中其余设备在悬停/选中时显示；图标放大至 18px 并重绘 `trash.svg`；设备名过长时手动截断加省略号。Delete button is mutually exclusive with metrics, always shown when disconnected, with a larger redrawn icon and ellipsis for long names.
- **feat**: 窗口模式顶部右侧显示全局上传/下载速度、全屏、断开/取消按钮；全屏隐藏设置/关于，展开左侧栏时全局网速占据其原位置。Windowed header hosts global rates plus fullscreen/disconnect buttons; fullscreen sidebar shows global rates in place of Settings/About.
- **fix**: 全屏浮出侧栏防误弹与防卡住：需先离开左侧热区并在左边缘停留 ≥150ms 才浮出，移出侧栏宽度即收起，失焦/移出窗口/切换全屏时重置待命状态。Prevent accidental or sticky fullscreen sidebar reveal.
- **feat**: 调整连接页显示区域、设备名称与地址、侧栏网络指标及强制断开按钮。Expand the remote viewport and add connection controls and network indicators.
- **feat**: 连接页顶部按钮进入远程控制全屏，左侧边缘浮出可展开设备栏，浮层不改变画面尺寸。Add control fullscreen with a floating, expandable sidebar.
- **fix**: FreeRDP 按原始像素绘制画面，窗口只裁切，鼠标按同一坐标映射；首次画面到达后才自动折叠侧栏。Keep rendering and pointer coordinates at native resolution and collapse the sidebar after the first frame.
- **fix**: 连接中取消/断开立即中止 FreeRDP 连接，不再等待 TCP 超时导致界面冻结；连接页标题内联显示连接状态与登录错误，取消后停留在配置页时不残留悬浮输入框。Abort pending FreeRDP connections immediately on cancel, show inline status/errors on the form page, and clean up overlaid editors when leaving the form.
- **test**: 新增连接中取消即时返回的回归测试 `rdp_cancel_while_connecting`。Add a regression test covering cancel-while-connecting responsiveness.
