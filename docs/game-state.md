# 脚本里的游戏状态

脚本表达式可以直接读下面这些量，不用按键就能按场合换部件，比如战斗时换一套、下雨时换湿衣服、过场里收起某个部件。它们只读，DX11 脚本和原生包都能用，不需要声明能力。

| 名字 | 值 |
|---|---|
| `game_state_ready` | 能读到游戏时为 1。其余各项只在它为 1 时有意义 |
| `game_in_world` | 正在大世界里，没有界面、过场和载入 |
| `game_in_ui` | 打开了遮住世界或暂停世界的界面，例如角色页 |
| `game_in_cutscene` | 过场动画、剧情对话或视频 |
| `game_loading` | 载入中 |
| `game_in_combat` | 小队在战斗中，包括首领战 |
| `game_in_boss_fight` | 首领战 |
| `game_raining`、`game_snowing` | 正在下雨、下雪 |
| `game_rain_intensity`、`game_snow_intensity` | 雨、雪的强度，由游戏给出。没有下时为 0 |

前四种场合同时最多一个为 1，登录界面全为 0。读不到时每一项都是 0，所以“不在战斗”要写成 `game_state_ready && !game_in_combat`。

```ini
[Constants]
global persist $outfit = 0
global $shown = 0

[Present]
$shown = $outfit
if game_in_combat
    $shown = 2
elif game_raining
    $shown = 3
endif
```

用另一个不保存的变量存最终结果，玩家在菜单里选的 `$outfit` 就不会被改掉。

战斗和天气会在很短的时间里来回跳，变化要持续 0.3 秒才算数，所以它们比画面晚 0.3 秒。场合的变化不等待。

## 开销

没有脚本读这些名字时，运行库不连接引擎，不建线程、不下钩子，也没有每帧开销。用到时，游戏主线程每 50 毫秒读一次，渲染线程每帧复制一份。超过 2 秒没有新的读数，全部回到 0。

## 日志

- `Game state for scripts on`　载入的脚本用到了这些量。
- `Game state active ready=1 in_world=1 …`　读数变化时每 10 秒最多记一行。`partial=` 后面是这个游戏版本里找不到的方法，对应的量一直为 0；`missing=` 表示整个功能没有接上。
