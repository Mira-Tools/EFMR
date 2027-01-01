# 脚本音效

原生包可以在换装、按键或动作的某一刻放一段声音，也可以让声音跟着角色走。游戏的声音全部由 Wwise 混音，外部音频进不去，所以这些声音由运行库直接送到系统默认输出，和游戏声音一起播放，只有本机听得到。

在 `ef-vulkan.mod` 的 `requires` 里声明 `native-sound`。没有包声明它时，运行库不建线程、不下钩子，也没有每帧开销。

```ini
[NativeSoundClick]
file = click.wav

[NativeSoundLine]
files = line1.ogg, line2.wav, line3.mp3
bus = voice
spatial = on
bone = Bip001_Head
cooldown = 8
duck_music = on

[CommandListSwitch]
$outfit = 1 - $outfit
sound.play = NativeSoundClick
sound.play = NativeSoundLine
```

`sound.play` 和 `sound.stop` 写在 `.efvk` 的任何命令表里，包括按键和菜单按钮调用的那些。同一帧里对同一个声音写多次，以最后一次为准，所以放在绘制段里也只会响一次；但绘制段每帧都执行，要自己加条件或 `cooldown`。

| 键 | 含义 | 默认 |
|---|---|---|
| `file`、`files` | 音频文件，路径相对脚本所在目录。二选一，`files` 最多 64 个。Windows 能解的格式都行：WAV、MP3、M4A、AAC、FLAC、WMA | 必填 |
| `pick` | 多个文件时怎么选：`no_repeat` 随机但不连续重复，`random` 完全随机，`in_order` 按顺序循环 | `no_repeat` |
| `bus` | `sfx`、`voice`、`bgm`，决定跟随游戏里的哪个音量 | `sfx` |
| `volume` | 0–4 | 1 |
| `pitch` | 播放速度，0.25–4。写两个数时每次在两者之间随机取 | 1 |
| `loop` | 循环到 `sound.stop` 为止。再次 `sound.play` 从头开始 | `off` |
| `fade` | 秒。循环音淡入和淡出，其他声音只在停止时淡出 | 0.05 |
| `cooldown` | 秒。这段时间内的 `sound.play` 不起作用 | 0 |
| `duck_music` | 播放时把音乐压到约三分之一 | `off` |
| `spatial` | 按位置算远近和左右 | `off` |
| `model` | 声音属于哪个角色，写 prefab 名，不带 `(Clone)`，不分大小写。在小队里找，省略时是当前操控的角色 | — |
| `bone` | 发声的骨骼。空格、下划线、大小写不影响 | `Bip001_Spine1` |
| `min_distance`、`max_distance` | 米。近于前者不衰减，远于后者听不到 | 1、20 |

- 一个文件最长 10 秒，整段解码后留在内存里。所有声音合计最多占 48 MB，超出时丢掉最久没用的，下次播放再读。脚本载入后会先读一半额度，其余等到第一次播放，那一次会晚几十毫秒。
- 同时最多 16 个声音，再多就结束最早的那个。
- 音量是 `volume` × 游戏总音量 × 对应分类的音量。游戏设了切到后台静音时，这里也静音。
- 空间化只有距离衰减和左右声像，没有遮挡和混响。听者是主相机。找不到角色或骨骼时听不到。
- `duck_music` 只压低运行库自己放的音乐，也就是[舞蹈配乐](motion.md)和 `bus=bgm` 的声音。游戏自己的背景音乐只能整个静音，不受它影响。
- 隐藏全部 Mod 时，正在放的声音淡出，期间的 `sound.play` 不起作用。F10 重读音频文件；声音声明没有变的话，正在放的会继续。

## 日志

- `Sound left out: <文件>: <原因>`　文件读不了或超过 10 秒。
- `Sounds <状态> declared= started= playing= memoryKB= thread= failed= volumes=`　`volumes` 依次是总音量、音效、语音、音乐。`thread=0` 表示还没有放过声音。`missing=` 列出当前游戏版本缺少的接口，这时声音照常播放，但没有位置，也不跟随游戏音量。
