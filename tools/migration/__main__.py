"""Review one native preview transaction or translate an independent author package."""

import argparse
import json
from pathlib import Path

from .transaction import Transaction


def main(argv=None):
    cli = argparse.ArgumentParser(description="核对单个 Mod 的独立预览。默认只读，不批量处理。")
    cli.add_argument("mod", type=Path, help="Mod 根目录、EFF mod.ini 或 BEM 包")
    cli.add_argument("--preview", type=Path, help="含 report.json 的独立预览目录")
    cli.add_argument("--author", choices=("inspect", "convert"), help="读取 EFF/BEM 作者包或转换为独立 EFMR 包")
    cli.add_argument("--mapping", type=Path, help="核对后的绘制和骨骼映射 JSON")
    cli.add_argument("--output", type=Path, help="新建的 EFMR 包目录")
    cli.add_argument("--catalog", type=Path, help="BEM 已验证的角色目录 JSON")
    cli.add_argument("--skeleton", type=Path, help="与目录配套的 BEM 骨架 JSON")
    cli.add_argument("--reference", type=Path, help="含已知 IB 选择条件的 EFMI 或 EFMR 文件或目录")
    cli.add_argument("--scripts", type=Path, help="可信的 efmi-rabbitfx-to-native/scripts 目录")
    cli.add_argument("--state", type=Path, help="同卷、Mods 树外的专用事务目录")
    cli.add_argument("--rolling-cb", type=int, metavar="SLOT", help="已验证的滚动骨骼配置 VS 常量槽，矩阵须在 vs-t0")
    group = cli.add_mutually_exclusive_group()
    for action, help_text in (("apply", "安装已核对且尚不存在的入口"), ("undo", "撤销该 Mod 上次安装"),
                              ("status", "只读核对事务记录"), ("recover", "恢复到中断前的状态")):
        group.add_argument("--" + action, dest="action", action="store_const", const=action, help=help_text)
    cli.set_defaults(action="plan")
    args = cli.parse_args(argv)
    metadata = args.catalog or args.skeleton or args.reference or args.rolling_cb is not None
    if args.author:
        if metadata and (args.author != "inspect" or not args.catalog):
            cli.error("映射资料只可用于 --author inspect 且需要 --catalog。")
        if args.action != "plan" or args.preview or args.scripts or args.state:
            cli.error("作者导入与原生入口事务不能混用。")
        if args.author == "inspect" and (args.mapping or args.output):
            cli.error("inspect 只读取源包。")
        if args.author == "convert" and not (args.mapping and args.output):
            cli.error("convert 需要 --mapping 和 --output。")
        from .author import run

        try:
            result = run(args.mod, args.mapping, args.output, catalog=args.catalog,
                         skeleton=args.skeleton, reference=args.reference, rolling_cb=args.rolling_cb)
        except (OSError, ValueError, KeyError, TypeError, ImportError) as exc:
            cli.error(str(exc))
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return
    if args.mapping or args.output or metadata:
        cli.error("请同时选择 --author inspect 或 --author convert。")
    needs_preview = args.action in ("plan", "apply")
    if needs_preview and not args.preview:
        cli.error("核对或安装必须指定 --preview。")
    if args.action != "plan" and not args.state:
        cli.error("此操作必须指定 --state。")
    try:
        tx = Transaction(args.mod, state=args.state, scripts=args.scripts)
        action = getattr(tx, args.action)
        result = action(args.preview) if needs_preview else action()
    except (OSError, ValueError, KeyError, TypeError, ImportError) as exc:
        cli.error(str(exc))
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
