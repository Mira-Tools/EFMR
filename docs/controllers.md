# 终末地手柄设置

打开 Mira 的「游戏 → EFMR → Mod 效果 → 手柄」。两个开关可以独立使用，修改后重新启动游戏。F10 不会重新选择手柄驱动。

## DualSense Edge

默认开启。Rewired 分别匹配驱动和手柄布局。常规布局能认出 Edge 的型号，专用驱动的布局和 Windows UWP 布局可能只列了普通 DualSense。只有原匹配失败时，EFMR 才用普通 DualSense 的型号重试。匹配布局时使用临时副本，保留轴、按钮和方向帽等检查，兼容数字型号、组合型号和产品名。游戏继续使用自己的 DualSense 扩展、按键和音频逻辑。Windows 仍然看到 Edge 本身及其音频端点。

要使用原生手柄功能，请让游戏直接看到 Sony 设备。若 Steam Input 或其他映射软件只向游戏提供虚拟 Xbox 手柄，游戏就收不到 Sony 的设备信息。

Rewired 在初始化时试写 USB 输出报文。普通 DualSense 使用 48 字节，部分 Edge 接口要求 64 字节；短写失败会让游戏退回普通手柄。EFMR 只在 Edge 游戏手柄接口声明 64 字节输出时，给 48 字节的 2 号输出报文补零，同步初始化和后续异步写入都适用。蓝牙报文、设备配置和其他接口不变。

用 DS5 Dongle 时，如果震动正常、手柄扬声器无声，请检查「适配器 → 音频 → 忽略音量调节」。选择「Windows 音量（UAC）」会保留游戏通过 HID 调节音量和解除静音的能力。该设置也影响耳机和麦克风，Mira 不会自动修改。

## 新款 Steam Controller

默认关闭。支持通过 Puck 接收器或 USB 线连接的一只新款手柄。按下左触控板对应地图键，上下滑动使用游戏的触控板手势。

- **Steam Input** 默认选中。通过 Steam 启动游戏并使用手柄布局。EFMR 只读取手柄报文，补充左触控板。若自定义布局还为左触控板分配了其他按键，请在 Steam 中移除冲突的绑定。
- **直连** 适合不通过 Steam 启动。先退出 Steam 和其他映射程序。EFMR 在游戏进程内把按键、扳机和摇杆提供给一个空闲的 XInput 玩家槽，并把双马达震动发回手柄。右触控板滑动转动视角，按下对应右摇杆按键。L4、R4 对应按下左右摇杆，L5、R5 对应压到底的左右扳机。手柄的桌面键鼠映射只在游戏前台临时停用，停止续期后由手柄恢复。

## 配置与诊断

`efmr-options.ini` 的 `[native]` 节中，`dualsense_edge` 默认为 `on`，`steam_controller` 默认为 `off`。后者开启后，`steam_input=on` 使用 Steam Input，`off` 使用直连。

打开功能日志后，在 `efmr.log` 查找以下记录。

- `DualSense Edge Rewired` 中的 `native`、`fallback`、`unmatched` 记录驱动选择，`ds5` 记录普通 DualSense 的查询。`nativeMaps` 和 `mapped` 分别记录原生匹配和兼容匹配到 DualSense 布局的次数。`mapRetries` 记录兼容重试次数。
- `DualSense Edge USB` 中的 `paddedSync` 和 `paddedAsync` 分别记录补齐的同步和异步报文次数。`syncFailures` 记录补齐后仍失败的同步写入。
- `observed=1` 表示已接入游戏的手柄类型诊断。`type=-1` 表示尚未观察到设备选择。当前版本选中完整 DualSense 布局时，`type=1`、`extension=1`、`touchIndex` 不小于零，且 `limited=0`。这些值来自游戏的识别结果，扬声器是否出声仍需在游戏中确认。
- `Steam Controller` 中的 `interfaces` 是手柄接口数，一个 Puck 可显示四个接口。`activations` 记录开始接收手柄状态的次数，`clicks` 记录左触控板按压。直连模式下 `slot` 为 0 至 3，-1 表示尚未分配。
