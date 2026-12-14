# 墨韵五笔86 (MoYun Wubi86)

高性能、高自由度的 Windows 原生 C++20 86 版五笔输入法，专注于 **纳秒级查表**、**中文词组自动算码**、**前缀联想补全** 与 **极简无打扰悬浮栏**。

## 架构概览

```text
宿主任意软件 (Notepad / Terminal / Edge / Win32)
   │  Windows TSF COM DLL (Wubi86TSF_x64.dll / Wubi86TSF_x86.dll)
   ▼  AppContainer 命名管道 (\\.\pipe\MoYunWubi86_IPC)
Wubi86Daemon.exe (单实例守护进程)
   ├─ C++20 核心引擎 (wubi_core)
   │   ├─ 25 进制零拷贝 mmap 词库 (wubi86.wbdic, 406,900 槽位 O(1) 寻址)
   │   ├─ 86 标准自动算码器 (7 万+ 汉字主码，支持自动组词编码)
   │   ├─ 增量用户词库 (%APPDATA%\MoYunWubi86\user_phrases.txt，热重载)
   │   └─ 连续内存前缀联想 (1/2/3 码前缀实时提示 ~后缀)
   └─ Direct2D + DirectWrite 渲染层
       ├─ 无焦点圆角候选窗 (支持 DPI 缩放与多显示器防遮挡)
       └─ 切入即现悬浮胶囊状态栏 (支持拖拽记位置、可选隐藏托盘图标)
```

## 核心特性

- **极速内核**：406,900 个 25 进制定长槽位直接内存映射，`O(1)` 寻址查词平均 < 10 ns；1～3 码前缀联想基于连续内存段扫描，微秒级响应。
- **自定义词组自动算码**：直接添加中文词组即可按标准 86 规则生成编码（例如 `愿力 -> drlt`、`淘天集团 -> igwl`），也支持 `tt=淘天集团` 自定义编码覆盖；支持全局快捷键 `Ctrl + Alt + A` 极速加词。
- **手感细节**：自定义词置顶、四码唯一自动上屏、第五码顶字上屏、`z` 键万能通配反查、`Shift` 切换中英文与中文标点。
- **悬浮输入法栏**：切到「墨韵五笔86」时自动浮现，切走自动隐藏，支持拖拽记忆位置及右键菜单开关悬浮栏/托盘图标。

## 构建方法

前置环境：Visual Studio 2022 (MSVC C++20 + CMake + Ninja) 与 Python 3。

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1
```

构建产物输出在 `dist\` 目录（包含 `Wubi86Daemon.exe`、`Wubi86TSF_x64.dll`、`Wubi86TSF_x86.dll`、`data\wubi86.wbdic`、`core_tests.exe`、`sandbox_cli.exe` 及安装脚本）。

## 安装与卸载

- **安装到系统**（需要管理员权限）：运行 `dist\install_tsf.bat`，自动部署到 `C:\Program Files\MoYunWubi86`、配置 AppContainer 权限、注册 x64/x86 TSF 并立即加入 `Win + Space` 输入法列表。
- **卸载**：在 Windows「设置 → 应用」中找到「墨韵五笔86」卸载，或运行 `uninstall_tsf.bat`（个人词库 `%APPDATA%\MoYunWubi86\user_phrases.txt` 默认保留）。
