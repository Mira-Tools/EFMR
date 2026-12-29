# EFMR 使用提示

## 在 Mira 中操作

- **手柄**　在「EFMR → Mod 效果 → 手柄」里设置 [DualSense Edge 和新款 Steam Controller](controllers.md)，下次启动游戏时生效。
- **角色搭配**　打开游戏悬浮窗，在角色名旁点「角色搭配」，即可保存和切换当前角色启用的整组 EFMR Mod。每个 Mod 沿用最近保存的选项。其他角色和加载器保持不变。
- **脚本动画**　在悬浮窗的「控件」页暂停、继续或调整[脚本动画](animation.md)的倍速。互斥组内一次只能播放一个动作，切换回来时从上次的位置继续。

## 处理快捷键冲突

两个 Mod 响应同一个按键时，在想停用快捷键的 Mod 文件夹里新建空文件 `efmr-menu-only.txt`，再按 F10。删除文件并按 F10 即可恢复。

这个设置也影响子文件夹和用 `[Key…]` 实现的旧菜单。原生菜单和 [Mira 控制通道](control.md#menu-only-setting)仍可使用。

## EFMI 脚本与作者工具

原有 EFMI 包可保留 INI。EFMR 支持资源复制修饰符、纹理过滤、部分旧式跨部件骨骼提取和着色器声明匹配。纯 DX11 哈希无法直接指认 Vulkan 程序。可用原生绘制记录核对目标后，在同一 ShaderOverride 中填写 `hash_vulkan`。详见[着色器兼容范围](shader-regex.md)和[资源查询](resource-queries.md)。

EFF 和 BEM 作者包可用[离线导入工具](author-import.md)生成单独的原生包。先核实目标 IB、顶点布局、材质和骨骼表。缺少可靠目标时保留游戏部件。原生脚本可用[动画曲线](animation.md)驱动材质或形态参数。

## 共享材质贴图

多个 Mod 的[材质贴图](materials.md#applying-textures)可以通过硬链接共享显存。内容完全相同的独立副本也能共享，每个文件的比较上限为 512 MiB。两种方式都要求颜色格式和缩图设置一致。

## 脚本兼容

[资源和资源池查询](resource-queries.md)可以读取纹理层数、缓冲区大小、资源池容量、槽位和身份。查询文件缓冲区大小时无需载入完整文件。

表达式支持 `tan`、`asin`、`acos`、`atan`、`sign`、`trunc`、`rsqrt`、`exp`、`exp2`、`log`、`saturate` 和 `random`。移位按有符号 32 位整数计算。`random(x)` 产生从零到 x 方向的随机值，不能用于静态文件加载条件或受限的原生菜单命令。

`vb0->HashRegion(0, 64)` 返回当前绘制所用首顶点起 64 字节的 XXMI 标识。两个参数分别为字节偏移和字节数。索引缓冲从首个索引算起。读取到视图末尾就停止。没有可用数据时返回 `-1`，未绑定资源时返回 `-2`，贴图返回 `-3`。
