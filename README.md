# 墨韵五笔86 (MoYun Wubi86)

高性能、高自由度的 Windows 原生 C++20 86 版五笔输入法，专注于 **纳秒级查表**、**中文词组自动算码**、**前缀联想补全**、**切入即现悬浮胶囊栏** 与 **单文件一键安装升级**。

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
       └─ 切入即现悬浮胶囊状态栏 (默认不占托盘区，支持拖拽记位置)
```

## 核心特性

- **丰富现代词库**：在基础 86 码表之上整合极点五笔与现代高频词表（如 `状态栏 -> udsu`、`输入法`、`快捷键`、`大模型`、`小程序` 等），且严格不改变 1/2/3 码传统简码顺序。
- **极速内核**：406,900 个 25 进制定长槽位直接内存映射，`O(1)` 寻址查词平均 < 10 ns；1～3 码前缀联想基于连续内存段扫描，微秒级响应。
- **自定义词组自动算码**：直接添加中文词组即可按标准 86 规则生成编码（例如 `愿力 -> drlt`、`淘天集团 -> igwl`），也支持 `tt=淘天集团` 自定义编码覆盖；全局快捷键 `Ctrl + Alt + A` 极速加词。
- **单文件一键安装与升级**：`MoYunWubi86-Setup-v<version>.exe` 内嵌 LZMS 压缩程序包，双击即可全新安装或无损升级（保留个人词库），并自动注册到 Windows「设置 → 应用」与 `Win + Space` 输入法列表。

## 安装与使用（普通用户）

1. 前往 GitHub **Releases** 下载最新的 `MoYunWubi86-Setup-v*.exe`。
2. 双击运行，点击 **「立即安装」**（已有旧版时会自动识别并显示 **「一键升级」**）。
3. 按 `Win + Space` 切换到 **「墨韵五笔86」** 即可使用；按 `Ctrl + Alt + A` 可随时加词。
4. 如需卸载，可在 Windows「设置 → 应用 → 墨韵五笔86」卸载（个人词库 `%APPDATA%\MoYunWubi86\user_phrases.txt` 默认安全保留）。

## 扩充默认词库

将 `.txt`（每行 `词组` 或 `词组\t权重`）或 `.yaml`（Rime 码表）放入 `data/extra/` 目录后重新编译，[compile_dict.py](tools/compile_dict.py) 会自动对多字词按 86 规则算码并合入 `wubi86.wbdic`。

## 从源码构建与发布

前置环境：Visual Studio 2022 (MSVC C++20 + CMake + Ninja) 与 Python 3。

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Version 1.0.0
```

产物输出在 `dist\` 目录（包含单文件安装包 `MoYunWubi86-Setup-v1.0.0.exe`）。推送 `v*` 标签到 GitHub 时，`.github/workflows/release.yml` 会自动运行编译、单测、冒烟测试、Payload 校验并发布 Release。
