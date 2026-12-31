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
