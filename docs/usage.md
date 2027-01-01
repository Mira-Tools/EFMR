# EFMR 使用提示

## 在 Mira 中操作

- **手柄**　在「EFMR → Mod 效果 → 手柄」里设置 [DualSense Edge 和新款 Steam Controller](controllers.md)，下次启动游戏时生效。
- **角色搭配**　打开游戏悬浮窗，在角色名旁点「角色搭配」，即可保存和切换当前角色启用的整组 EFMR Mod。每个 Mod 沿用最近保存的选项。其他角色和加载器保持不变。
- **脚本动画**　在悬浮窗的「控件」页暂停、继续或调整[脚本动画](animation.md)的倍速。互斥组内一次只能播放一个动作，切换回来时从上次的位置继续。

## 播放 MMD 动作

把一套动作放进运行目录的 `Motions\<名字>`，里面放动作 `.vmd`、镜头 `.vmd` 和音乐。文件名带 `camera` 或「镜头」的当作镜头，按 F10 后生效。[`efmr-motion.ini`](motion.md#settings) 可以绑定播放、暂停和切换的按键，设置音量、循环、镜头距离，以及是否全队一起跳。还可以绑定按键来[移动舞台和每个人的位置](motion.md#placing-the-dancers)，用[鼠标拉动角色](motion.md#pulling-with-the-mouse)。在动作文件夹的 `set.ini` 里能指定[谁来跳](motion.md#who-dances)，不在队里的角色会临时站上来；也能让[两人的手碰到一起](motion.md#hands-that-touch)。

动作按角色自己的骨架换算，不挑体型，也不用先在 Blender 里转换。角色移动、进入战斗、剧情或加载时自动停止，并回到游戏原来的动作。

EFF 的舞蹈包先用[离线导入工具](author-import.md#dances-of-eff-packages)转换，再把生成的文件夹放进 `Motions`，用法相同。

## 换某个角色的配音语言

[`efmr-voices.ini`](voices.md) 可以让某几个说话人用另一种已经下载的配音语言，其余人不变。战斗短语音一起换，剧情和长语音的时长、口型也跟着换。还可以用 `.bevoice` 语音包替换单条语音。

## 换开屏角色

[`efmr-login.ini`](login.md) 可以把登录画面上的管理员换成游戏里的另一名角色，播放它自己的待机动作。装好的 Mod 照常显示。

## 换成手机布局

`efmr-options.ini` 的 [`phone_layout`](phone-layout.md) 把界面换成游戏自带的触屏布局，操作仍按键盘鼠标处理。

## 让专属冲刺一直播放

[`efmr-dash.ini`](dash.md) 可以在一直按着冲刺时重复角色的专属冲刺动作，松手就停。体力、速度和操作都不变。

## 处理快捷键冲突

两个 Mod 响应同一个按键时，在想停用快捷键的 Mod 文件夹里新建空文件 `efmr-menu-only.txt`，再按 F10。删除文件并按 F10 即可恢复。

这个设置也影响子文件夹和用 `[Key…]` 实现的旧菜单。原生菜单和 [Mira 控制通道](control.md#menu-only-setting)仍可使用。

## 看性能

在 `efmr-options.ini` 里写 `perf_key=f9`，按 F10 后再按 F9，左上角出现[性能小窗](visibility.md#performance-panel)：帧时间、最近一次卡顿、显存，以及最占处理器的三个 Mod。再按一次关闭，关闭时没有开销。

## EFMI 脚本与作者工具

原有 EFMI 包可保留 INI。EFMR 支持资源复制修饰符、纹理过滤、部分旧式跨部件骨骼提取和着色器声明匹配。纯 DX11 哈希无法直接指认 Vulkan 程序。可用原生绘制记录核对目标后，在同一 ShaderOverride 中填写 `hash_vulkan`。详见[着色器兼容范围](shader-regex.md)和[资源查询](resource-queries.md)。

EFF 和 BEM 作者包可用[离线导入工具](author-import.md)生成单独的原生包。先核实目标 IB、顶点布局、材质和骨骼表。缺少可靠目标时保留游戏部件。原生脚本可用[动画曲线](animation.md)驱动材质或形态参数。

对于已核验的交互式服装投射脚本，EFMR 会在游戏已启用几何着色器且顶点输入可读取时执行[位置投射](position-projection.md)。无法确认输入时保留原绘制。旧版隐藏界面脚本须通过完整签名识别，Alt+1 才会联动[游戏界面可见性](visibility.md)。按 Esc 可恢复显示。

## 共享材质贴图

多个 Mod 的[材质贴图](materials.md#applying-textures)可以通过硬链接共享显存。内容完全相同的独立副本也能共享，每个文件的比较上限为 512 MiB。两种方式都要求颜色格式和缩图设置一致。

## 脚本兼容

表达式可以读[战斗、天气、过场等游戏状态](game-state.md)，按场合自动换部件。

一行无法识别时，只有所在的 `[TextureOverride]` 或 `[ShaderOverride]` 段不生效，同一网格上的其他段和其他 Mod 照常运行。`[Constants]`、`[Present]` 和按键回调跳过这一行后继续执行。引用了不存在的 `CommandList`、`CustomShader`、`Preset` 或几何资源的行会被忽略。如果这样会让模型只剩隐藏而没有替换，则保留游戏原来的部件。原生 `.efvk` 入口仍须全部有效。

`[TextureOverride]` 里的 `override_vertex_count`、`override_byte_stride`、`uav_byte_stride`、`iteration`、`expand_region_copy`、`deny_cpu_read`、`format`、`width`、`height` 和两个 `_multiply` 设置只针对 D3D11 资源，这里读过后忽略，日志的 `ignoredSettings` 是它们的数量。替换网格使用自己的缓冲区，不需要抬高顶点上限。没有写值的行也会忽略。

名字的写法与 XXMI 相同：

* `global`、`persist` 和 `locked` 的先后顺序不限。
* 命名空间的第一段可以含空格和连字符，例如 `$\My Lib\on`。资源、资源池和命令列表的名字可以含连字符。
* 自己的命名空间里没有声明的变量、`CommandList`、`CustomShader`、`Resource` 和 `Pool`，会到加载器目录的 `d3dx.ini` 里找。`d3dx.ini` 的 `[Constants]` 会执行，`[Present]` 和按键段不读。`CommandListUnbindAllRenderTargets` 总是可用。
* `filename` 和着色器路径先相对脚本查找，找不到再从加载器目录算起，例如 `Mods\Name\part.buf`。
* `hash` 可以省略前导零，也可以加 `0x`。写错的哈希会列在日志的诊断里。

### 格式、资源和贴图文件

* 全部 DXGI 格式名都认识，也可以写编号，例如 `format = 28`、`match_format = 31`。表达式里写错的 `DXGI_FORMAT_…` 会报错，不再等于 0。
* `mono`、`raw` 和非目标槽的 `set_viewport` 没有作用，`resolve_msaa` 等同 `copy`。其他不认识的修饰词会让这一行报错。
* `store` 的目标可以是 `$PoolName[…]`，来源可以是池元素或 `->Region(…)`。`store_async` 与 `store` 相同。`$PoolName[*] = null` 恢复 `pool_variable_default_value`。
* `vbN->ElementOffset(…)` 会报错。Vulkan 着色器里没有 HLSL 语义名，无法确定要改哪个顶点属性。`->ElementFormat` 只支持把 `vb2` 的 `BLENDINDICES` 改成 `R16G16B16A16_UINT`。
* DDS 可以是贴图数组或立方体，着色器用 `Texture2DArray`、`TextureCube` 读取，按 `Texture2D` 读取时得到第一层。旧式文件头的全部常见格式都能读，包括 `BC4S`、`BC5S`、`L8`、`A8`、`R5G6B5` 和浮点格式。体积贴图和立方体数组视图不支持。没有写 `type` 的 `.bmp`、`.jpeg`、`.gif`、`.tif` 按图片处理。

### 操作数和槽位

* `thread_group_count_x/y/z`、`dispatch_number` 和 `indirect_offset` 读作 0。`cs`、`gs`、`hs`、`ds`、`so0` 到 `so3` 和这些阶段的槽位读作未绑定（`-0`），赋值会忽略。
* `scissor_left/top/right/bottom` 取当前绘制的裁剪矩形，没有记录时取整个目标。
* `->BindFlags` 返回 `-1`，未绑定时返回 `-2`。`D3D11_BIND_…` 是固定数值。`vs->cb_mask` 和 `ps->srv_mask` 与 XXMI 一样为 0。
* `PoolName->LastFrame(索引)` 返回元素上次写入的 `frame_number`，没写过是 0。
* `byte_width` 决定缓冲区大小，优先于 `array`，`copy_desc` 也按它改大小。
* `bb`、`r_bb`、`f_bb` 只能作为绘制目标，作为来源会报错。`special = draw_3dmigoto_overlay` 忽略。

### 系统光标

`cursor_mask` 和 `cursor_color` 是当前系统光标的两张位图，可以赋给资源或着色器槽，也可以和 `null` 比较，用来自己画鼠标指针。行的顺序从下到上。换了光标形状才重新读取，动画光标只取第一帧。黑白光标没有 `cursor_color`，着色器同时要求两张图时这一笔不画。

### 与 DX11 的顺序差异

以下两种情况的执行结果与 XXMI 不同。EFMR 保持原来的行为，只在日志和 `ef_audit` 里列出段名、文件和行号，数量是日志里的 `repeatedSections` 和 `reorderedOverrides`。

* 同一命名空间里同名的段（`[Constants]`、`[Present]` 除外）：XXMI 只认第一个，EFMR 全部生效。
* 同一哈希、同一优先级的 `[TextureOverride]`：XXMI 按命名空间和段名排序，EFMR 按文件和书写顺序。写 `match_priority` 可以让两边一致。

### 不会触发命令的部分

游戏自身的计算派发不触发命令。只写了 `cs_5_0`、`gs_5_0` 等阶段的 `[ShaderRegex]` 计入日志的 `unsupportedRegex`。`[ClearRenderTargetView]` 等四个段没有对应的 Vulkan 调用，不会执行。

### 自定义着色器的固定状态

`[CustomShader]` 总是在游戏当前状态上修改，没写的项保持原样。`flags`、三个 `_state_merge`、`multisample_enable` 和 `antialiased_line_enable` 因此只读过不处理。

* 混合：`blend`、`alpha`、`mask` 可以带 `[0]` 到 `[7]`。不带序号的先应用到全部目标，再由带序号的覆盖。支持五种混合运算、`blend_factor[0]` 到 `[3]` 和 `src_alpha_sat`。`src1_*` 需要双源输出，会拒绝。`mask` 按十六进制读，`10` 到 `15` 仍按十进制。
* 深度与模板：`depth_enable`、`depth_write_mask`、`depth_func`、`stencil_*`。`stencil_front` 依次是比较函数、通过、深度失败和模板失败的操作。
* 光栅：`cull`、`front`、`fill`、`topology`、`depth_bias`、`depth_bias_clamp`、`slope_scaled_depth_bias`、`depth_clip_enable`、`scissor_enable`、`sample_mask`、`alpha_to_coverage`。`topology` 不支持 `point_list`。`fill=wireframe` 和 `depth_clip_enable=false` 要求游戏启用了相应的显卡特性。
* `ps=null` 只写深度和模板。`vs=null` 不支持。
* `sampler=linear_filter`、`point_filter` 或 `anisotropic_filter` 只影响画在窗口上的内容。游戏绘制沿用原来的采样器。
* `run=BuiltInCustomShaderDisableScissorClipping`、`BuiltInCustomShaderEnableScissorClipping` 和 `[ShaderOverride]` 的 `disable_scissor` 可用。

游戏管线把某项设为动态状态时，除混合常量和裁剪矩形外都无法覆盖，这一笔会保留游戏原来的绘制，日志的 `custom reject` 行写明是哪一项。

[资源和资源池查询](resource-queries.md)可以读取纹理层数、缓冲区大小、资源池容量、槽位和身份。查询文件缓冲区大小时无需载入完整文件。

表达式支持 `tan`、`asin`、`acos`、`atan`、`sign`、`trunc`、`rsqrt`、`exp`、`exp2`、`log`、`saturate` 和 `random`。移位按有符号 32 位整数计算。`random(x)` 产生从零到 x 方向的随机值，不能用于静态文件加载条件或受限的原生菜单命令。

`vb0->HashRegion(0, 64)` 返回当前绘制所用首顶点起 64 字节的 XXMI 标识。两个参数分别为字节偏移和字节数。索引缓冲从首个索引算起。读取到视图末尾就停止。没有可用数据时返回 `-1`，未绑定资源时返回 `-2`，贴图返回 `-3`。
