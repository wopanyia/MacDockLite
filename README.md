# MacDock Lite — 只要 Dock 栏的极简程序坞

从 [MacDock v3.2](https://github.com/wanghcongcong-lulu/MacDock)（作者：爱运动的Cc）二次开发而来。
**只保留 macOS 风格程序坞（Dock），其余全部剥离**：源码从 29,911 行降到约 6,000 行，产物仍是
单文件、静态 CRT、零依赖的 exe。

> 原项目基于 MIT License 开源，本派生版本同样遵循 MIT，并保留原作者署名。

---

## 保留了什么

| 能力 | 说明 |
| --- | --- |
| 鱼眼放大 | 高斯曲线驱动，弹簧物理，60/120/144/240Hz 自适应 |
| 运行指示点 | 圆点 / 流光胶囊 / 不显示，三档可切 |
| 点击行为 | 未运行→启动并弹跳；运行中→前置或最小化；前台单窗→最小化 |
| 拖拽排序 | 按住图标左右拖即可重排，拖离 Dock 自动取消固定（带烟雾消散） |
| 外部拖入 | 从桌面/资源管理器拖 exe、lnk、文件夹进 Dock 即固定；拖到废纸篓即删除 |
| 悬停气泡 | macOS 风格毛玻璃 tooltip |
| 五套皮肤 | 冰晶玻璃 / 黑曜石 / 凝霜白 / 赛博极光 / 无底托悬浮 |
| 智能隐藏 | 可选：被窗口遮挡或全屏时自动滑出屏幕，触边唤出 |
| 多显示器 | 可跟随鼠标切换所在屏幕 |
| 右键菜单 | 逐项操作 + 全局设置（皮肤、指示点、任务栏模式等），无需独立设置窗口 |
| 配置持久化 | `%APPDATA%\MacDock\config.json`，手工编辑即时"重新加载配置"生效 |
| 任务栏联动 | 保留 / 隐藏 / AppBar 避让三档，退出与崩溃均自动还原系统任务栏 |

## 删掉了什么（原项目 24 个模块）

顶部 macOS 菜单栏 · 灵动岛（胶囊/刘海屏）· 液态玻璃控制中心 · 3D 台前调度 · Stage Switcher ·
启动台 Launchpad · Spotlight 聚焦搜索 · 通知中心与系统通知接管 · 8 款桌面小组件 ·
神奇漏斗 Genie 最小化 · 全局窗口红黄绿按钮 · Dock 音乐胶囊与网易云歌词 · 系统托盘抽屉 ·
下载文件夹堆叠 · 电源中心 · 天气服务 · 独立偏好设置窗口 · 全局热键与热角 · 开机自启 ·
安装向导与官网源码。

> 因此源码里不再有 `MediaSession` / `NotificationFeed` / `TrayBridge` / `SystemAudio` /
> `HotkeyManager` / `StageManager` / `WindowTrafficLights` 等模块与全部 `winrt::` 媒体、通知 API。

---

## 目录结构

```
src/
  main.cpp            入口：单实例保护 + 崩溃时兜底还原任务栏
  app/                App 主循环、Config（精简后的配置）、Theme（深浅色）
  core/               弹簧积分、帧时钟、日志、字符串/数学工具
  dock/               ★ DockWindow（双窗口：渲染窗 + 输入窗）、DockLayout、DockEffects、DockTooltip
  render/             D3D11/D2D 设备、Composition 宿主、毛玻璃底托、LiquidGlass 绘制原语
  shell/              应用解析、图标提取与缓存、窗口追踪、启动器、回收站、拖放、全屏检测、任务栏控制
  ui/                 毛玻璃右键菜单、macOS 原生图标矢量生成
res/                  图标、版本信息、DPI 感知清单
```

---

## 编译

需要 **Visual Studio 2022（含「使用 C++ 的桌面开发」）+ Windows 10/11 SDK + CMake 3.25+**：

```bat
build.cmd
```

或手动：

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
```

产物：`dist\MacDockLite.exe`（约 1 MB，静态 CRT，无需运行时）。

---

## 使用

1. 双击 `MacDockLite.exe`，Dock 出现在屏幕底部中央。
2. **右键空白处** → 添加应用、换皮肤、切运行指示、切任务栏模式、开关智能隐藏。
3. **右键图标** → 打开 / 定位文件 / 从 Dock 移除 / 自定义图标 / 关闭窗口 / 强制退出 / 卸载。
4. 想改细节（图标大小、放大倍率、毛玻璃模糊、间距……）直接编辑
   `%APPDATA%\MacDock\config.json`，再右键「重新加载配置」。
5. 首次运行默认「隐藏 Windows 任务栏」；不习惯就在右键菜单切回「保留原生任务栏」。

---

## 已知取舍

- **无独立设置界面**：所有外观参数走 `config.json` + 右键菜单，代码量因此少了 1,200 行。
- **无窗口缩略图预览**：原版悬停可看实时缩略图，精简版只保留文字气泡。
- **无音乐/托盘/Dock 电源**：右侧仅保留废纸篓，分割线右侧自动列出未固定的运行中应用。
