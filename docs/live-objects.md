# 作用于游戏对象的脚本段

多数 Mod 只改绘制。本页的段改的是绘制背后的 Unity 对象，在游戏主线程执行，只影响本机。它们写在[原生包](materials.md)的 `.efvk` 入口里。没有包声明这些能力时，运行库不建线程、不下钩子，也没有每帧开销。

## 节点偏移

改过手型或腿长后，游戏仍按原来的身材摆放武器和脚，武器会悬空，鞋会插进地里。在 `requires` 里声明 `engine-nodes`，就能移动节点本身，挂在上面的特效、阴影和没有替换的部件会一起动。

```ini
[NativeNodeWeapon]
model = chr_0000_example_postmodel
anchor = Root/PropBone_Root/PropBone_01
child = wpn_example
offset = 0, $lift, 0
rotate = 0, 0, 0, 1
active = $outfit == 1

[NativeNodeRoot]
model = chr_0000_example_postmodel
node = Root/Bip001
offset = 0, $heels, 0
```

| 键 | 含义 |
|---|---|
| `model` | prefab 名，不带 `(Clone)`，不分大小写。世界模型和界面模型名字不同，各写一段 |
| `anchor` | 挂点路径，从模型根往下写。移动挂点下唯一激活的物体 |
| `child` | 该物体的名字。省略时，挂点下有两个激活物体就不处理 |
| `node` | 要移动的节点自身，与 `anchor` 二选一 |
| `offset` | 位移，单位米，在父空间。节点最多 0.2，道具最多 2，超出的按长度缩短 |
| `rotate` | 四元数 x、y、z、w，左乘到游戏给出的旋转上，自动归一化 |
| `active` | 为零时把节点交还给游戏 |

所有值都是标量表达式，在本帧的命令、按键、菜单和曲线之后求值，所以[动画驱动器和曲线](animation.md#duration-and-frequency-drivers)可以直接驱动道具。算出来不是数时，这一段当帧停用。路径里的节点名要完全一致。一个入口对同一模型最多写 64 段。

运行库处理小队成员和菜单里的角色，每秒找四次新模型，每帧在动画之后、布料之前移动节点。读到的姿态与上次写入的不同，就当成游戏给的新原值，所以每帧由动画重写的节点和只设置一次的节点都能用。段停用时写回原值，游戏后来写过的保留。道具离开挂点后不再改动。两段指向同一节点时，按加载顺序由第一个启用的生效。隐藏全部 Mod 会全部交还。

### 日志

- `Engine nodes model <名字> rules=<匹配的段数>`　每个模型记一次，可以据此填写 `model`。
- 路径找不到或不唯一时，单独记一行，写明文件、段和路径。
- `Engine nodes active …`　依次是段数、启用数、模型数、已解析的节点（`bound`）和正在移动的节点（`moved`）。由动画重写的节点会让 `writes` 一直增加。`menus=0` 表示没有接上菜单角色，`pausedFrames=0` 表示游戏暂停时不处理。

## 骨骼规则

抬手时肩甲不动，胳膊会从里面穿出来；屈膝时护膝也要跟着让开。声明 `bone-rules` 后，可以让一根骨按另一根骨转了多少来转动。规则读源骨相对绑定姿势的角度，换算成目标骨的附加旋转，叠加在游戏给的姿势上。

```ini
[NativeBoneRulePadL]
model = chr_0000_example_postmodel
source = Bip001_L_UpperArm
target = Shoulder_Pad_L
swing = 0, 0, 1
turn = 0, 0, 1
curve = 0:0, 40:5, 120:60
strength = $pad
active = $outfit == 1

[NativeBoneRuleStrapL]
model = chr_0000_example_postmodel
source = Shoulder_Pad_L
target = Strap_L
twist = 0, 0, 1
turn = 0, 0, 1
factor = -0.5
limit = -20, 0
```

| 键 | 含义 |
|---|---|
| `model` | prefab 名，与 `NativeNode` 相同。世界模型和界面模型各写一套 |
| `source`、`target` | 读哪根骨、转哪根骨。只写骨名，空格、下划线和大小写不影响 |
| `twist` | 读源骨绕这根轴自转的角度，-180 到 180 |
| `swing` | 读源骨绕这根轴摆动的角度，绕自身长度方向的自转不算在内。与 `twist` 二选一 |
| `along` | 源骨的长度方向，只用于 `swing`。省略时取绑定姿势里最远的子骨的方向 |
| `turn` | 目标骨绕哪根轴转 |
| `factor` | 读到的角度乘以它，就是要加的角度，-10 到 10 |
| `limit` | 与 `factor` 一起用，要加的角度的下限和上限 |
| `curve` | 与 `factor` 二选一。`读到的角度:要加的角度`，按前者从小到大写，最多 32 个点，中间线性插值，两端保持不变 |
| `strength` | 标量表达式，乘在要加的角度上，默认 1，范围 -10 到 10 |
| `active` | 为零时把目标骨交还给游戏 |

- 轴写在骨自己的坐标系里，不用是单位长度。`twist`、`swing`、`along` 用源骨的，`turn` 用目标骨的。角度单位是度，正方向按 Unity 的左手系。
- 一根骨可以既是某条规则的目标又是另一条的源，运行库先算前者，与书写顺序无关。几条规则转同一根骨时，按加载顺序依次叠加。规则互相依赖成环时，环上的规则全部停用，日志写明是哪几条，其他规则照常。不同包里同一 `model` 的规则放在一起排。
- `twist` 在正负 180 度处会跳变，`curve` 的两端应取一样的值，或者换一根不会转那么多的骨来读。
- 每帧在游戏摆好身体之后、布料之前计算，所以布料会跟着动。跳[动作](motion.md)的角色先摆舞蹈姿势，再算规则，再算手的接触和裙摆。
- 一个入口对同一模型最多写 64 条。停用、隐藏全部 Mod 或 F10 后不再有这一段时，目标骨恢复成游戏的姿势；游戏后来写过的保留。

### 日志

- `Bone rules declared=<条数> looped=<成环停用的条数>`　每次载入写一行。成环的规则另有 `Bone rule left out: …`，写明文件、段和骨名。
- `Bone rules model <名字> rules=<匹配的条数>`　每个模型记一次，可以据此填写 `model`。
- 找不到骨、`swing` 的轴与骨的长度方向平行时，单独记一行，那一条规则不生效。
- `Bone rules active …`　依次是总条数、成环、启用、在场的模型和已绑定的规则（`bound`）。`writes` 是写骨次数，目标骨由动画重写时会一直增加。

## 引擎材质

绘制层只看得到编译后的着色器和常量，调不了光滑度这类属性，也换不了着色器变体。声明 `engine-materials` 后，可以改游戏自己的材质：属性、关键字、Pass 和渲染队列。常量和变体由游戏按新值准备，换了网格的绘制自动继承。

```ini
[NativeEngineMaterialSkirt]
mesh = S_actor_example_cloth_01_lod0
mesh = S_actor_example_cloth_01_lod1
slot = 0
float = _Smoothness, $gloss
color = _BaseColor, $r, $g, $b, 1
keyword = _CLEARCOAT, $coat
pass = DepthOnly, 0
queue = 3000
active = $outfit == 2
```

| 键 | 含义 |
|---|---|
| `mesh` | 渲染器所用网格的名字，不分大小写。可以写 1 到 8 行，例如同一部件的各级 LOD |
| `slot` | 材质槽，从 0 开始，默认 0 |
| `float` | 属性名和一个值，最多 32 行 |
| `color`、`vector` | 属性名和四个值，最多 16 行和 8 行 |
| `keyword` | 关键字和开关，大于 0.5 打开，最多 32 行。关键字只含大写字母、数字和下划线 |
| `pass` | 着色器 Pass 名和开关，大于 0.5 打开，最多 16 行 |
| `queue` | 渲染队列，取整后限制在 0 到 5000。-1 用着色器自己的队列 |
| `active` | 为零时还原全部值 |

- 值是标量表达式，与节点偏移同时求值，所以菜单滑条、[动画驱动器和曲线](animation.md#duration-and-frequency-drivers)的输出可以直接写进来，例如 `float = _EmissionWeight, $glow` 或 `keyword = _CLEARCOAT, $glow > 1`。只在数值变化时写材质。任何一个值算出来不是数，整段当帧停用。
- 游戏收集模型的渲染器之前，运行库把指定槽的材质换成这个渲染器专用的副本。游戏之后把副本当原件，受击、溶解等特效结束后仍是它。特效播放期间，新值也写进游戏临时复制的材质，特效自己正在控制的属性除外。
- 规则出现前就在场的小队成员和菜单角色，由游戏自己的接口重新收集一次，每个模型只做一次。武器、NPC 等其他模型下次加载时生效。
- 段停用、隐藏全部 Mod 或 F10 后不再有这一段时，写回开始时读到的值。游戏没有保留读取 Pass 开关的接口，所以停用后按写过的值推断：关过的还原为开，只开过的还原为关。
- 材质没有的属性会跳过，并在日志记一次。多个段改同一属性时，按加载顺序由第一个启用的生效。
- 换了关键字后，着色器变体随之改变，按着色器哈希匹配的规则可能对不上。按索引缓冲匹配的部件不受影响。

### 日志

- `Engine materials <网格> slots=<槽数> sections=<段数>`　接管了一个渲染器。
- `Engine materials active …`　依次是段数、启用数、专用副本数（`copies`）和正在改的属性数（`held`）。`writes` 和 `effectWrites` 是写入次数，`refreshed` 是重新收集过的模型数。

## 游戏特效

声明 `engine-effects` 后，可以在骨骼上挂游戏自带的粒子、光环等特效。只按名字向游戏要，由游戏加载、播放和回收，不能挂包里自己的特效。

```ini
[NativeEffectHalo]
effect = P_common_scanning_02_start
model = chr_0000_example_postmodel
bone = Bip001_Head
offset = 0, 0, 0.1
active = $halo
repeat = on
```

| 键 | 含义 |
|---|---|
| `effect` | 特效 prefab 的名字，不带目录和 `.prefab`，大小写照游戏数据里的写 |
| `model` | 挂在哪个角色身上，写 prefab 名，不带 `(Clone)`，不分大小写。小队成员和菜单角色都会找。省略时是当前操控的角色，换人后跟着换 |
| `bone` | 骨骼名，空格、下划线、大小写不影响。省略时是模型的根 |
| `offset` | 位移，单位米，在骨骼自己的空间。只在特效开始时读一次 |
| `rotate` | 是否跟着骨骼转，默认 `on` |
| `active` | 必填。变为非零时开始，变为零时结束，特效自带的淡出照常播放 |
| `repeat` | 特效自己放完后，只要 `active` 还不为零就再来一次。默认 `off`，一次 `active` 只放一遍 |

- 一段最多同时有一个特效，一个入口最多 32 段。
- 骨骼消失、角色离开小队或菜单关闭时结束特效，角色回来后重新开始。换场景时游戏会清掉所有特效，之后按需要重新开始。隐藏全部 Mod、F10 和切掉整个包时都会结束，F10 后仍要播的重新开始。
- 特效的大小和速度跟游戏世界一致，不随骨骼缩放。

### 日志

- `Effects <状态> sections= active= playing= started= ended= failures=`　依次是段数、要播的、正在播的、开始过和由运行库结束的次数。`menus=0` 表示没有接上菜单角色。
- `Effects … the game cannot load <名字>`　游戏里没有这个特效。这一段要等 `active` 归零后才会再试。

方法签名、返回结构和空参数取自 2027-01-01 本机安装的游戏，状态机用假对象离线测过。**没有在游戏里验证。**
