# 《使命》H2 触屏移植层

面向步步高 @ibox H2 V3.20，支持 JZ4720 NAND 和 JZ4750L eMMC，分辨率 480×272。保留触摸界面，加入可改键的机身按键、可折叠小地图、天气效果和场景预载。

本仓库发布 H2 适配源码、差异补丁和工具。原游戏和字库有独立的权利归属，**不提供游戏安装包或资源下载**。请使用有权使用的上游代码与数据。详见 [来源与许可](NOTICE.md)。

![游戏设置，V3.20 固件模型](docs/h2-settings-tabs.png)
![机身按键，V3.20 固件模型](docs/h2-device-settings.png)

## 使用

从桌面打开《使命》，点地面移动，点右上角小地图收起或展开。短点头像普攻，长按施法。机身左键默认普攻，退出键默认施法。点底部小房子打开菜单，在「游戏设置 → 机身按键」中改键，点确定保存。

| 本地构建输出 | H2 安装位置 |
| --- | --- |
| `dist/程序/使命.bda` | `A:\应用\程序\使命.bda` |
| `dist/应用/数据/使命/MISSION.PAK` | `B:\应用\数据\使命\MISSION.PAK` |

同格式资源包可继续使用，升级前退出游戏，只替换 A 盘程序。B 盘同目录的设置和存档请保留。详见 [安装与操作](使用说明.txt)。

## 从源码构建

Windows PowerShell、Git、Python 3.11 或 3.12。使用 Git 克隆可同时取回固定版本的 [H2 SDK](https://github.com/HelloClyde/BBKH2-bda-sdk)。

```powershell
git clone --recurse-submodules https://github.com/HelloClyde/BBKH2-Mission.git
cd BBKH2-Mission
python -m pip install -r sdk/requirements-build.txt
$tc = ./sdk/scripts/setup-toolchain.ps1
python -B -X utf8 prepare.py --fetch
python -B -X utf8 build.py --clean --toolchain "$tc"
```

准备脚本首次运行时会稀疏检出 [H1 上游](https://github.com/HelloClyde/BBKH1-Mission-PC/tree/218f47bdc558c07fac6702919c1e129cdc5c60a3)，核对文件指纹，在本地生成 `native/` 和小地图。已有对应检出可改用 `python -X utf8 prepare.py --source <上游根目录>`。后续仅修改 H2 源码时直接重新构建即可。

默认使用 SDK 图标，构建 BDA 不需要完整资源包。首次安装需另外准备资源。把合法持有的 `DataLib.dat`、`DataLibIndex.dat`、`ascii.bin`、`HZK_LIB.BIN` 和 `cjk16.bin` 放入 `data/`，再运行 `python -B -X utf8 build.py --toolchain "$tc" --zip` 生成本地安装包 `dist/使命-H2.zip`。

[构建细节与验证记录](docs/BUILD.md) · [源码发布说明](docs/RELEASE.md)
