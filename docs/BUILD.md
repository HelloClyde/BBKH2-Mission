# 构建与验证

SDK 固定提交为 `e4ef27262d7ec4446b685845aca09a37553701cb`，H1 基线为 `218f47bdc558c07fac6702919c1e129cdc5c60a3`。Git 检出缺少 SDK 时运行 `git submodule update --init sdk`。使用源码 ZIP 时在解压后的工程根目录执行下列命令，然后从 README 安装 Python 依赖的步骤继续。

```powershell
git clone https://github.com/HelloClyde/BBKH2-bda-sdk.git sdk
git -C sdk checkout --detach e4ef27262d7ec4446b685845aca09a37553701cb
```

`prepare.py` 读取 UTF-8 文本，统一换行为 LF，按 `patches/sources.json` 校验 SHA-256，重定位数据引用后应用行编辑。补丁头 `@@ 起始行 删除行数 @@` 使用基线的一起始行号，后续以加号开头的行是插入内容。要重新生成，请先保留本地修改并移走旧的 native 目录。更新地图素材可重跑 `python tools/pack_minimap.py --source vendor/h1/assets/mission-ui/minimap`。

默认图标由 SDK 生成。需要自定义图标时提供有权使用的 assets/icon.png 和系统中文字体。构建脚本检查 ELF 入口、BDA 标题、类型、长度、双图标、头部校验和及载荷。CI 在 Windows 上执行构建，只上传校验清单。版本标签另外发布 Git 跟踪的源码，不打包子模块内容。

## 首次发布验证

本地环境为 Windows、Python 3.11.5、Pillow 12.3.0、MIPS GCC 15.2.0。使用默认图标构建，配合本地数据验证。

| 输出 | SHA-256 |
| --- | --- |
| 使命.bda | `6653fe071cd9d5e1ff0643bb9b39d7f279113a3bf55ab6e354377f86c6147a17` |
| mission.bin | `ec47c9ba5df1257db315396245e10d97f71043671d9dd6ec9311761d0746bf56` |
| MISSION.PAK | `1c8957c87ac99387de7610d324b2fc921deead64fb8da0939b1b9dd371037480` |

- 本地 MIPS 测试验证小地图、字形和场景预载。使用本地资源执行 tools/check_minimap.py、tools/check_dialogue.py 和 tools/check_map_preload.py，需要 Unicorn、pyelftools 和 Pillow。
- V3.20 固件模型在 JZ4720、JZ4750L 上验证改键、触屏战斗、保存、读档和退出。完整回归可使用 `python tools/check_port.py --lab <H2实验环境目录>`，另需 verify_sdk.py、verify_sd.py、pyfatfs 和自备固件。
- 真机安装的是自定义图标版。默认图标版与其 MIPS 载荷一致，默认图标版本身只做了模型验证。README 截图取自 V3.20 固件模型。
