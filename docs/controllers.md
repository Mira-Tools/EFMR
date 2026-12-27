# 终末地手柄设置

打开 Mira 的「游戏 → EFMR → Mod 效果 → 手柄」。两个开关可以独立使用，修改后重新启动游戏。F10 不会重新选择手柄驱动。

## DualSense Edge

默认开启。Rewired 找不到 Edge 驱动时，EFMR 会用普通 DualSense 的型号重试驱动选择，沿用游戏的触控板、震动和音频逻辑。Windows 仍然看到 Edge 本身及其音频端点。如果游戏以后能直接识别 Edge，EFMR 会保留匹配结果。

要使用原生手柄功能，请让游戏直接看到 Sony 设备。若 Steam Input 或其他映射软件只向游戏提供虚拟 Xbox 手柄，游戏就收不到 Sony 的设备信息。

## 新款 Steam Controller

默认关闭。支持通过 Puck 接收器或 USB 线连接的一只新款手柄。按下左触控板对应地图键，上下滑动使用游戏的触控板手势。

- **Steam Input** 默认选中。通过 Steam 启动游戏并使用手柄布局。EFMR 只读取手柄报文，补充左触控板。若自定义布局还为左触控板分配了其他按键，请在 Steam 中移除冲突的绑定。
- **直连** 适合不通过 Steam 启动。先退出 Steam 和其他映射程序。EFMR 在游戏进程内把按键、扳机和摇杆提供给一个空闲的 XInput 玩家槽，并把双马达震动发回手柄。右触控板滑动转动视角，按下对应右摇杆按键。L4、R4 对应按下左右摇杆，L5、R5 对应压到底的左右扳机。手柄的桌面键鼠映射只在游戏前台临时停用，停止续期后由手柄恢复。

## 配置与诊断

`efmr-options.ini` 的 `[native]` 节中，`dualsense_edge` 默认为 `on`，`steam_controller` 默认为 `off`。后者开启后，`steam_input=on` 使用 Steam Input，`off` 使用直连。

打开功能日志后，在 `efmr.log` 查找以下记录。

- `DualSense Edge Rewired` 中的 `native`、`fallback`、`unmatched` 分别记录原生匹配、兼容匹配和未匹配的次数。`ds5` 记录以普通 DualSense 型号出现的查询。匹配成功只能说明选到了驱动。
- `Steam Controller` 中的 `interfaces` 是手柄接口数，一个 Puck 可显示四个接口。`activations` 记录开始接收手柄状态的次数，`clicks` 记录左触控板按压。直连模式下 `slot` 为 0 至 3，-1 表示尚未分配。
