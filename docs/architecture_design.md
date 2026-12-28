# DailyCard 整体技术架构设计方案

## 一、核心架构原则与七层职责全景

本项目采用 **「现代 C++17 核心层 + 轻量 WebView 渲染层」** 混合架构，严格遵循**单一职责分层（一层只负责一类功能）**与**依赖倒置原则（DIP，模块间仅依赖纯虚接口而非具体实现）**。针对跨平台诉求，将下层细分为 **L6 跨平台基础设施与桌面抽象层（PAL）** 与 **L7 操作系统原生适配层**，Linux X11 和 Windows 11 x64 各自提供原生适配器，共用领域服务、持久化、网关和前端。

```mermaid
flowchart TD
    subgraph Render["视觉与交互侧"]
        L1["L1 视图渲染层 (HTML / CSS / TS)"]
    end

    subgraph Core["平台无关 C++ 核心侧 (Linux / Windows 100% 共享)"]
        L2["L2 表现桥接与窗口编排层 (IPC Router & Shell Coordinator)"]
        L3["L3 核心业务领域层 (CheckIn / 3x3 Buffer / Curator Pipeline)"]
        Ports["领域端口契约 (Pure Virtual Interfaces: IRepository / ILlm / ISearch)"]
        L4["L4 数据持久层 (SQLite Repositories / Seed Loader / Prompt Store)"]
        L5["L5 外部知识与模型网关层 (Anthropic / DDG+SearXNG Search / Lexbor)"]
        L6["L6 跨平台基础设施与桌面抽象层 PAL (IWindow / IWebView / ITray / IHttp)"]
    end

    subgraph OS["L7 操作系统原生适配层 (按平台条件编译切换)"]
        L7_Linux["platform/linux_x11 (Linux: GTK3 + X11 + WebKit2GTK + AyatanaTray)"]
        L7_Win["platform/win32 (Windows 11: Win32 HWND + Edge WebView2 + NotifyIcon)"]
    end

    Boot["Composition Root (app/main.cpp 唯一依赖注入装配点)"]

    L1 <-- "JSON-RPC 双向消息桥" --> L2
    L2 --> L3
    L2 --> L6
    L3 --> Ports
    L4 -. "实现数据端口" .-> Ports
    L5 -. "实现外部能力端口" .-> Ports
    L4 --> L6
    L5 --> L6
    L7_Linux -. "实现 PAL 系统契约" .-> L6
    L7_Win -. "实现 PAL 系统契约" .-> L6
    Boot -. "实例化并按接口组装" .-> L2
    Boot -. "实例化并按接口组装" .-> L3
    Boot -. "实例化并按接口组装" .-> L7_Linux
```

### 各层单一职责与正负面边界清单

| 层级 | 核心职责（只做什么） | 严禁越界（绝不做什么） | 依赖对象 |
| :--- | :--- | :--- | :--- |
| **L1 视图渲染层** | 渲染慵懒风悬浮胶囊、知识卡片与设置抽屉；处理 CSS 过渡动画；采集点击意图并发出 Action | 严禁判断打卡规则、严禁自行发起外部 HTTP 请求、严禁直接访问本地存储 | 仅依赖前端 `BridgeClient` 协议契约 |
| **L2 表现桥接与窗口编排层** | 解析前端 IPC 请求并转发给 L3；将领域状态映射为前端 `ViewModel`；编排多窗口显隐、悬浮窗吸附坐标与托盘菜单联动 | 严禁编写缓冲槽水位算法或去重规则；严禁直接 `#include` GTK/X11/Win32 原生头文件 | L3 业务接口 + L6 PAL 桌面抽象接口 |
| **L3 核心业务领域层** | 13:30 打卡周期状态机、三按钮状态流转、冷启动种子卡引导、`≥ 9` 双水位缓冲槽管理、Agentic 检索→提取→合成→200字校验编排 | **零第三方库头文件、零 OS 条件编译宏**；严禁感知 SQL 语句、HTTP 状态码细节或窗口像素 | 仅依赖自身定义的领域纯虚端口（Ports）与 C++17 标准库 |
| **L4 数据持久层** | 封装 SQLite 建表、Schema 迁移、事务读写（缓冲队列、已学指纹库、打卡流水、配置项）、内置种子卡与 Prompt 模板读取 | 严禁决定何时补货或何时重置打卡；严禁硬编码 `/home/...` 或 `C:\...` 路径 | 实现 L3 仓储接口；路径依赖 L6 `IPlatformPaths` |
| **L5 外部知识与模型网关层** | 适配 Anthropic `/v1/messages` 协议；执行免 Key 技术网页检索与域名加权；使用 HTML5 DOM 引擎剥离网页噪音提取正文与代码段 | 严禁直接操作数据库；严禁自行创建系统 socket（统一走 L6 `IHttpClient`） | 实现 L3 网关接口；网络传输依赖 L6 `IHttpClient` |
| **L6 跨平台基础设施与 PAL 契约层** | 定义窗口、WebView、托盘、屏幕度量、系统路径、单实例锁、主线程派发器等纯虚接口；提供跨平台通用 HTTP、日志与定时线程池实现 | 接口头文件中严禁泄漏任何平台专属类型（如 `GtkWidget*`、`HWND`） | 向 L2/L4/L5 暴露纯虚契约，由 L7 实现 |
| **L7 OS 原生适配层** | 调用具体操作系统的窗口管理器、系统托盘、WebView 内核句柄与系统目录 API，忠实履行 L6 PAL 接口语义 | 严禁掺杂任何与“打卡/知识卡”相关的业务逻辑；平台间目录物理隔离 | 唯一允许引入 OS 原生 SDK 与 `webview` 底层句柄的层 |

---

## 二、下层与跨平台适配深度设计（Linux 本机 → Windows 平滑移植）

结合本机实测环境（**Ubuntu 22.04.5 LTS · GNOME X11 会话 · WebKit2GTK 4.1 · Ayatana AppIndicator3**）与 Windows 11 桌面环境，下层拆出细粒度系统适配契约与多表面窗口模型：

### 1. 多表面窗口模型（规避 X11/Windows 透明窗通病）
若将右上角小胶囊与展开的大卡片放入同一个常驻大尺寸透明窗口，在 X11 与 Windows 上会导致**透明空白区拦截桌面底层鼠标点击**，且动态 `Move + Resize` 右对齐窗口在 GNOME Mutter 合成器下易产生单帧闪烁。因此 L2 `ShellCoordinator` 通过 L6 `IWindowSurface` 管理三个逻辑表面：
1. **`PillSurface`（常驻悬浮胶囊窗，`168×52 px`）**：无边框、RGBA 透明背景、置顶（Always-on-top）、跳过任务栏与 `Alt+Tab`，支持拖拽并持久化屏幕相对位置。
2. **`CardSurface`（预热隐藏卡片弹窗，`456×384 px`）**：启动时隐藏预热（与胶囊共享同一 WebEngine 上下文节省内存），点击胶囊时根据 `IScreenMetrics` 可用工作区边界计算弹窗坐标。失去焦点或打卡完成后自动隐藏，超长正文可在卡片内滚动。
3. **`SettingsSurface`（按需懒加载标准窗口，`760×540 px`）**：仅在用户打开“设置 / 学习足迹”时动态创建，关闭时立即销毁 WebView 释放内存，日常驻留零额外开销。

### 2. Linux 与 Windows 的 L7 平行适配映射表

| L6 PAL 纯虚接口 | 本机首期实现（`src/platform/linux_x11/`） | Windows 11 实现（`src/platform/win32/`） |
| :--- | :--- | :--- |
| **`IWindowSurface`** | `GtkWindow` + X11 EWMH Hints（`gtk_window_set_decorated(false)`、`keep_above`、`skip_taskbar_hint`、GDK RGBA Visual 透明通道） | Win32 `HWND`（`WS_POPUP`、`WS_EX_TOPMOST \| WS_EX_TOOLWINDOW`，DWM 透明合成） |
| **`IWebViewHost`** | WebKit2GTK 4.1 与 `dailycard://` 本地资源 | Edge WebView2 映射 `web-ui/dist`，通过 WebMessage 传递原生请求与事件 |
| **`ISystemTray`** | `libayatana-appindicator3`（本机已安装开发库及 GNOME 扩展，原生支持托盘图标切换与菜单回调） | Win32 `Shell_NotifyIconW` + 原生弹出菜单 `TrackPopupMenu` |
| **`IScreenMetrics`** | GDK `GdkMonitor`（获取主屏/当前屏排除顶部顶栏后的 Workarea 矩形及 DPI 缩放比） | Win32 `MonitorFromPoint` + `GetMonitorInfoW(rcWork)` + `GetDpiForSystem` |
| **`IPlatformPaths`** | XDG 规范（配置 `~/.config/dailyCard`，数据库 `~/.local/share/dailyCard`，日志 `~/.cache/dailyCard`） | 工作区内的 `.dailycard/{config,data,cache}`，拒绝 C 盘与目录联接 |
| **`ISingleInstanceGuard`** | POSIX 文件锁（`flock` 锁定 `$XDG_RUNTIME_DIR/dailycard.lock`） | Win32 命名互斥量（`CreateMutexW("Local\\DailyCard.Desktop")`） |
| **`ISecretObfuscator`** | 本机轻量密钥混淆存储（可选对接 `libsecret` Keyring） | Windows `DPAPI`（`CryptProtectData` 用户态原生加密 API Key） |

### 3. 在 Windows 11 上运行

在 C 盘以外的仓库根目录执行 `build-windows.cmd`。脚本通过 vswhere 查找 MSVC x64，需要 Windows SDK、CMake、Ninja、Node.js 和 npm。首次构建需要联网下载依赖。程序使用本机 WebView2 运行时。移动仓库后需要重新构建，因为资源和数据路径绑定到构建时的工作区。

运行 `build\src\app\DailyCard.exe` 后，左键点击悬浮窗即可阅读种子卡，右键进入设置。填写支持 Anthropic Messages 协议的 HTTPS 地址、API Key 和模型名称，测试连接并保存。SearXNG 地址可选。可在“足迹与缓冲槽”中手动触发补充。

Windows 版通过 WinHTTP 抓取公开网页，沿用系统代理和证书策略，不附带模型密钥、Windows 登录凭据或 Cookie。检索优先使用已配置的 SearXNG。标准库符号可以通过 cppreference.cn 的符号索引定位，通用搜索依次尝试 DuckDuckGo 和必应。正文提取会排除参考手册的导航目录。

模型请求使用 CPR 和 libcurl，禁止重定向。连接超时为 20 秒。发生连接错误或超时时，只有确认请求尚未发出才会自动重试一次。可在 `.dailycard/cache/logs/dailycard.log` 中按检索规划、网页提取、卡片合成、校验入库四个阶段排查问题。某个搜索渠道报错后，仍可从其他渠道获得有效文档。

按住悬浮窗文字或圆点，移动至少 4 个逻辑像素后即可拖动。Windows 使用原生鼠标捕获，以按下时的抓取点定位窗口。其他平台和未能捕获鼠标的手势使用累计位移取整，避免显示缩放导致小数位移丢失。可在 Node.js 24 下运行 `npm --prefix web-ui test` 验证手势处理。

点击悬浮窗的减号收纳到托盘，单击托盘图标或再次启动可展开卡片。右键托盘图标可以切换“开机自启动（登录时）”或彻底退出。自启动默认关闭，开启后仅在当前用户的 Windows Run 启动项中登记带引号的程序路径。移动目录前先取消勾选。

数据库与打卡记录保存在 `.dailycard/data/dailycard.db`，自定义提示词保存在 `.dailycard/config/prompt_templates.json`，日志、临时文件与 WebView2 配置保存在 `.dailycard/cache/`。整个目录由 Git 忽略。DPAPI 密文绑定当前 Windows 用户，不能直接复用 Linux 的密钥密文。

---

## 三、接口设计规范与核心契约骨架

### 1. 接口设计八条工程铁律
1. **纯虚无状态契约（Pure Abstract Interface）**：所有跨模块/跨层依赖均定义为 `I` 开头的纯虚类，不含任何非静态数据成员，提供 `virtual ~IFoo() = default;`，并显式 `delete` 拷贝与移动构造/赋值以防对象切片。
2. **接口头文件零泄漏（Zero Header Leakage）**：`include/dailycard/ports/` 与 `include/dailycard/pal/` 下的接口头文件，**严禁 `#include` 任何第三方库头文件**（如 `nlohmann/json.hpp`、`sqlite3.h`、`cpr/cpr.h`、`webview.h`）或 **OS 原生头文件**（`<gtk/gtk.h>`、`<X11/Xlib.h>`、`<windows.h>`）。
3. **显式构造器依赖注入（Constructor DI，禁全局单例）**：禁止模块内部调用全局单例获取协作者；所有接口依赖统一通过构造函数以 `std::shared_ptr<IFoo>` 或 `std::unique_ptr<IFoo>` 注入，确保任意模块可被 `GMock` 独立打桩测试。
4. **统一无异常错误返回模型（`Result<T>`）**：跨层接口边界统一返回 `Result<T>`（基于 `tl::expected<T, Error>`），禁止第三方库异常穿透接口边界。统一错误体包含分类错误码（`ErrorCode`）、模块来源与诊断信息。
5. **跨层数据传输使用纯值对象（DTO / Domain Struct）**：接口入参与返回值一律采用纯值语义 `struct`（如 `Card`、`CardGroup`、`WindowSpec`、`AppSettings`），避免跨层共享可变指针。
6. **主线程与后台线程职责强隔离**：
   - 凡涉及 GUI/窗口/托盘的 PAL 接口，规定只能在主事件循环线程调用；后台线程必须通过 `IMainThreadDispatcher::post(...)` 切回主线程。
   - 凡涉及网络抓取与 LLM 推理的耗时接口，均在后台线程执行，并统一接收 `const CancelToken&` 支持应用退出时的快速协作式取消。
7. **L1 ↔ L2 前后端 IPC 统一信封协议**：
   - 前端请求：`{ "id": "req-1", "method": "card.nextWithCheckIn", "params": {} }`
   - 后端响应：`{ "id": "req-1", "ok": true, "data": { ... }, "error": null }`
   - 后端主动广播：`{ "event": "shell.stateUpdated", "payload": { ... } }`
8. **编译期可见性物理隔离**：通过 CMake 将接口头文件置于 `INTERFACE` 库，具体实现源码（`.cpp` 及私有 `.hpp`）封闭在各模块私有 `src/` 目录，不向其他业务模块暴露实现头文件路径。

### 2. 核心纯虚契约 C++17 签名定义

#### （1）L3 数据仓储端口（`include/dailycard/ports/i_card_repository.hpp`）
```cpp
#pragma once
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <optional>
#include <string>
#include <vector>

namespace dailycard::ports {

class ICardRepository {
public:
    virtual ~ICardRepository() = default;
    ICardRepository(const ICardRepository&) = delete;
    ICardRepository& operator=(const ICardRepository&) = delete;

    // 查看队首待推送卡片（直接关闭弹窗时不消费）
    virtual Result<std::optional<domain::Card>> peekFrontCard() = 0;
    // 原子操作：弹出队首卡片并记入已学/已掌握去重历史表
    virtual Result<void> consumeCard(const std::string& cardId,
                                     domain::ConsumeReason reason,
                                     const std::string& cycleId) = 0;
    // 获取当前缓冲槽内未推送卡片总数（用于 < 9 低水位补货判定）
    virtual Result<std::size_t> countBufferedCards() = 0;
    // 获取历史与在途总卡片数（用于判断是否需要导入首次启动种子卡）
    virtual Result<std::size_t> countTotalKnownAndBufferedCards() = 0;
    // 事务批量追加 3x3 递进卡片组至槽尾
    virtual Result<void> appendCardGroups(const std::vector<domain::CardGroup>& groups) = 0;
    // 导出历史已学 + 当前在途的精简主题指纹清单（供 Prompt 去重注入）
    virtual Result<std::vector<domain::TopicFingerprint>> listAllTopicFingerprints() = 0;

protected:
    ICardRepository() = default;
};

class ISeedCardLoader {
public:
    virtual ~ISeedCardLoader() = default;
    // 读取内置 resources/seed_cards.json 标杆中高难度种子卡组
    virtual Result<std::vector<domain::CardGroup>> loadSeedGroups() = 0;
};

} // namespace dailycard::ports
```

#### （2）L3 外部知识检索与模型网关端口（`include/dailycard/ports/i_knowledge_gateways.hpp`）
```cpp
#pragma once
#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <string>
#include <vector>

namespace dailycard::ports {

struct SearchHit {
    std::string title;
    std::string url;
    std::string snippet;
    int authorityBoost{0}; // 权威技术域名加权分 (cppreference / man7 / lwn / kernel.org 等)
};

struct ExtractedDocument {
    std::string url;
    std::string title;
    std::string cleanContent; // 剥离导航/广告后的高信噪比正文与代码说明
};

class IWebSearchEngine {
public:
    virtual ~IWebSearchEngine() = default;
    // 支持默认免 Key DuckDuckGo HTML 检索，以及可选自定义 SearXNG 实例地址覆盖/降级
    virtual Result<std::vector<SearchHit>> search(
        const std::string& query,
        const domain::SearchConfig& searchCfg,
        std::size_t maxResults,
        const CancelToken& token) = 0;
};

class IContentExtractor {
public:
    virtual ~IContentExtractor() = default;
    virtual Result<ExtractedDocument> fetchAndExtract(
        const std::string& url, std::size_t maxChars, const CancelToken& token) = 0;
};

class ILlmClient {
public:
    virtual ~ILlmClient() = default;
    // 阶段1：结合去重指纹与 Prompt，规划 3 个不重叠的 C++/Linux 检索方向与搜索词
    virtual Result<std::vector<domain::SearchTopicPlan>> planSearchTopics(
        const domain::LlmConfig& cfg,
        const std::string& basePrompt,
        const std::vector<domain::TopicFingerprint>& excludedTopics,
        const CancelToken& token) = 0;
    // 阶段2：基于抓取的真实网页资料，提炼生成 3 组 × 3 张 ≤200 字递进卡片
    virtual Result<std::vector<domain::CardGroup>> synthesizeCardGroups(
        const domain::LlmConfig& cfg,
        const std::string& basePrompt,
        const std::vector<ExtractedDocument>& references,
        const std::vector<domain::TopicFingerprint>& excludedTopics,
        const CancelToken& token) = 0;
};

} // namespace dailycard::ports
```

#### （3）L6 PAL 桌面宿主抽象契约（`include/dailycard/pal/i_desktop_shell.hpp`）
```cpp
#pragma once
#include "dailycard/common/result.hpp"
#include <functional>
#include <string>
#include <vector>

namespace dailycard::pal {

struct Rect { int x{0}; int y{0}; int width{0}; int height{0}; };

struct WindowSpec {
    std::string id;
    Rect bounds;
    bool frameless{true};
    bool transparent{true};
    bool alwaysOnTop{true};
    bool skipTaskbar{true};
    bool resizable{false};
};

class IWindowSurface {
public:
    virtual ~IWindowSurface() = default;
    virtual void show() = 0;
    virtual void hide() = 0;
    virtual bool isVisible() const = 0;
    virtual void setPosition(int x, int y) = 0;
    virtual Rect getBounds() const = 0;
    virtual void setFocusLossHandler(std::function<void()> onBlur) = 0;
};

class IWebViewHost {
public:
    virtual ~IWebViewHost() = default;
    virtual Result<void> loadAppRoute(const std::string& route) = 0;
    virtual void bindRpcHandler(
        std::function<void(const std::string& reqJson,
                           std::function<void(const std::string& respJson)> reply)> handler) = 0;
    virtual void broadcastEvent(const std::string& eventJson) = 0;
};

struct TrayMenuItem {
    std::string id;
    std::string label;
    bool enabled{true};
    bool isSeparator{false};
};

class ISystemTray {
public:
    virtual ~ISystemTray() = default;
    virtual Result<void> initialize(const std::string& iconNameOrPath,
                                    const std::string& tooltip) = 0;
    virtual void updateMenu(const std::vector<TrayMenuItem>& items) = 0;
    virtual void setActionHandler(std::function<void(const std::string& itemId)> onAction) = 0;
};

} // namespace dailycard::pal
```

---

## 四、技术选型、高星开源部件与依赖托管规范

### 1. 高星开源组件清单（BOM）

| 模块领域 | 选用开源方案 / 标准库 | GitHub Stars | 封装接口归属 | 选型理由与工程优势 |
| :--- | :--- | :--- | :--- | :--- |
| **前端视图构建** | **TypeScript + Tailwind CSS + Vite** | Vite ★ 70k+ / Tailwind ★ 85k+ | L1 视图层 | 无重型框架开销，编译为极轻量静态资源（`< 50KB`），精准还原暖纸哑光慵懒风与平滑过渡动效 |
| **跨平台 WebView** | WebKit2GTK 与 WebView2 | 系统运行时 | L7 实现 `IWebViewHost` | 各平台使用原生内核，前端共用同一套 IPC 消息。 |
| **系统托盘** | Linux: **`libayatana-appindicator3`**<br/>Win32: **`Shell_NotifyIconW`** | Ubuntu 官方桌面标准 | L7 实现 `ISystemTray` | 本机已安装 `libayatana-appindicator3-dev` 与 GNOME AppIndicator 扩展，完美适配 Ubuntu 顶栏托盘 |
| **HTTP / TLS 网络** | **[libcpr/cpr](https://github.com/libcpr/cpr)** (基于 `libcurl`) | **cpr ★ ~7.5k / curl ★ ~37k** | L6 实现 `IHttpClient` | 现代 C++ 接口；完美支持真实网页抓取必需的自动重定向、HTTP/2、gzip/brotli 解压、TLS 校验与代理支持 |
| **HTML5 解析清洗** | **[lexbor/lexbor](https://github.com/lexbor/lexbor)** | **★ ~1.7k+** (PHP 8.4+ 官方内核) | L5 实现 `IContentExtractor` | 纯 C99 零依赖、极速且符合 WHATWG HTML5 标准，原生内置 **CSS Selector**，精准剥离导航/脚本并提取技术正文与代码 |
| **本地数据库** | **[SRombauts/SQLiteCpp](https://github.com/SRombauts/SQLiteCpp)** + **SQLite3** | **★ ~2.8k** | L4 实现 `I*Repository` | 现代 C++ RAII 封装，单文件 ACID 事务保证 `3×3` 批量入槽与消费去重绝不损坏，Linux/Windows 数据库文件二进制直接通用 |
| **JSON 编解码** | **[nlohmann/json](https://github.com/nlohmann/json)** | **★ ~51.0k** | L2 / L4 / L5 内部私有依赖 | C++ 生态最高星 JSON 库，用于 IPC 协议序列化、种子卡解析及 Anthropic Messages API 报文处理 |
| **错误返回类型** | **[TartanLlama/expected](https://github.com/TartanLlama/expected)** | **★ ~4.2k** | 全层通用 `Result<T>` | C++23 `std::expected` 标准参考实现（单头文件兼容 C++17），实现零异常跨接口错误传递 |
| **日志组件** | **[gabime/spdlog](https://github.com/gabime/spdlog)** | **★ ~29.8k** | L6 实现 `ILogger` | 极速异步滚动日志，便于诊断后台 3×3 网页检索与 LLM 生成链路耗时与异常 |
| **测试与 Mock** | **[google/googletest](https://github.com/google/googletest)** | **★ ~35.0k** | `tests/` 独立测试集 | 借助 `GMock` 直接 Mock 纯虚接口，在无网、无图形界面的环境中秒级验证全部业务状态机 |

### 2. 依赖分层托管规范（已定稿）
Linux 和 Windows 共享组件版本，各平台分别对接宿主环境。
1. **系统底层运行库复用宿主环境**：
   - Linux 下通过 CMake `find_package` / `PkgConfig` 直接链接系统开发包：`gtk+-3.0`、`webkit2gtk-4.1`、`ayatana-appindicator3-0.1`、`CURL`、`SQLite3`、`Threads`、`X11`。
   - Windows 11 使用 Windows SDK 与 WebView2 运行时。构建时下载 WebView2 SDK 1.0.3537.50 并静态链接加载器，CPR 使用 curl 8.19.0 和 Schannel，SQLiteCpp 使用随附 SQLite。
2. **上层纯 C/C++ 轻量组件由 CMake 统一托管固定版本（Git Tag / Commit Hash 锁定）**：
   - CMake 通过带 SHA-256 校验的版本归档获取 CPR、Lexbor、SQLiteCpp 和其他缺失的依赖。Linux 复用系统 curl 和 SQLite。

---

## 五、核心业务管线与容错设计

### 1. 冷启动种子卡开箱体验（已定稿）
- 应用首次启动创建空 SQLite 数据库时，L3 初始化流程检查 `countTotalKnownAndBufferedCards() == 0`：
  - 立即通过 `ISeedCardLoader` 读取内置 `resources/seed_cards.json`（装入前期验收通过的 **3 组 × 3 张共 9 张中高难度 C++ / Linux 标杆样卡**）事务写入缓冲槽。
  - **体验效果**：用户刚装好应用、尚未配置 Anthropic API Key 时，桌面右上角即可正常点亮“今日待拾”，完整体验查看卡片、`已学过`、`再来一个`、`打卡` 变暗与收纳托盘闭环；待用户在设置中填妥 API Key 且缓冲槽余量跌破 `9` 张时，后台自动无缝衔接在线抓取补货。

### 2. 免 Key 网页检索源与防波动策略（已定稿）
L5 `CompositeWebSearchEngine` 实现 `IWebSearchEngine` 接口，内置双通道检索与权威加权：
1. **默认免 Key 通道（`DuckDuckGoHtmlSearchProvider`）**：解析 DuckDuckGo HTML 轻量端检索结果，零额外 API Key 配置成本，开箱即用。
2. **权威技术域名加权排序**：对检索结果按域名信噪比重排，优先提权 `cppreference.com`、`man7.org`、`kernel.org`、`lwn.net`、`isocpp.org`、知名系统级开源仓库与深度技术博客，自动剔除需要登录/付费墙或纯视频页面。
3. **可选自定义 `SearXNG` 通道（`SearxngSearchProvider`）**：在配置项 `SearchConfig` 中预留可选的 `searxngBaseUrl`；若用户配置了自建或公共 SearXNG 实例地址，优先请求其 JSON/HTML 搜索接口（失败自动降级或互备），彻底规避单一搜索引擎网络波动。

### 3. 打卡/换卡与低水位静默 Agentic 抓取补货时序

```mermaid
sequenceDiagram
    autonumber
    actor User as "用户"
    participant UI as "L1 WebView 前端"
    participant Shell as "L2 ShellCoordinator"
    participant Svc as "L3 DailyCardService"
    participant Repo as "L4 SqliteCardRepo"
    participant Pipe as "L3 CuratorPipeline (后台线程)"
    participant Ext as "L5 Search + Lexbor + Anthropic"

    User->>UI: 点击「再来一个」或「打卡」
    UI->>Shell: IPC invoke("card.checkIn" / "card.nextWithCheckIn")
    Shell->>Svc: completeAndAdvance()
    Svc->>Repo: consumeCard(cardId, reason, cycleId)
    Svc->>Repo: peekFrontCard() + countBufferedCards()
    Repo-->>Svc: 返回下一张卡片 (0ms 本地读取) + 剩余 8 张
    Svc-->>Shell: 返回新状态 (checkedIn=true, nextCard)
    Shell-->>UI: 更新视图 / 若为「打卡」则自动隐藏 CardSurface 并将 Pill 变暗

    Note over Svc,Pipe: 检测到缓冲槽余量 8 < 9 且已配置 LLM Key，异步触发补货 (防重入锁保护)
    Svc-)Pipe: triggerReplenishAsync()
    Pipe->>Repo: listAllTopicFingerprints() (历史已学 + 槽内 8 张)
    Pipe->>Ext: 1. planSearchTopics(Prompt + 去重指纹)
    Ext-->>Pipe: 返回 3 至 4 个检索方向及检索词，第四个作为备选
    Pipe->>Ext: 2. search(多渠道检索与域名加权) + fetchAndExtract(Lexbor)
    Ext-->>Pipe: 返回网页摘录，跨主题去重后必须有 3 组有效资料
    Pipe->>Ext: 3. synthesizeGroups() 按资料分组生成九张卡
    Ext-->>Pipe: 返回 3 组 × 3 张递进卡片及其对应的来源链接
    Pipe->>Pipe: 校验组内顺序、来源、200 字上限和重复主题
    Pipe->>Repo: appendCardGroups(groups) (槽内恢复至 17 张)
    Pipe-)Shell: postToMainThread(BufferUpdatedEvent)
```

模型网关用 `g1s1` 至 `g3s3` 九个必填字段约束合成结果。模型为每张卡选择本组资料编号并提供一段原文。网关去除空白和行内格式标记后，确认摘录为对应正文中连续的 12 至 100 个字符，再将编号还原为实际抓取的 URL。摘录只用于本轮核对，不写入数据库。原文匹配能验证出处，无法证明模型的推论正确。缺项、错组或内容校验失败时，管线只允许自动纠正一次。仍不合格时整批拒绝入库，保留已有卡片。

### 4. 每日 `13:30` 打卡周期判定与休眠唤醒保障
- **逻辑周期标识（`CycleId`）**：由 `CheckInDomainService` 根据配置的刷新时刻（默认 `13:30`）计算当前归属的逻辑打卡周期 ID（例如 `2026-11-25 10:00` 归属周期 `2026-11-24_1330`；跨过 `2026-11-25 13:30` 后进入新周期 `2026-11-25_1330`）。
- **挂钟对齐防漂移**：L6 定时调度器按系统挂钟（Wall Clock）周期性比对当前 `CycleId`；无论是准点到达 `13:30`，还是设备休眠后在 `15:00` 唤醒，一旦检测到跨入新周期，立即发布 `CycleRolloverEvent`，由 L2 `ShellCoordinator` 自动将悬浮窗从托盘隐藏态或变暗态恢复至桌面右上角**“今日未打卡”亮态**。

---

## 六、物理目录结构与 CMake 编译期模块隔离

```text
dailyCard/
├── CMakeLists.txt                     # 顶层构建与平台选择开关 (LINUX / WIN32)
├── cmake/
│   └── Dependencies.cmake             # 双层依赖管理：系统库探测 + FetchContent 锁定版本
├── docs/
│   ├── product_design.md              # 已定稿产品设计方案
│   └── architecture_design.md         # 已定稿整体技术架构设计方案
├── resources/
│   ├── prompts/default_curator.md     # 内置健壮抓取与防浅显 Prompt 模板
│   ├── seed_cards.json                # 内置 9 张中高难度 C++/Linux 初始标杆种子卡
│   └── icons/                         # 悬浮窗与系统托盘图标资源
├── web-ui/                            # [L1] 视图渲染层源码 (TS + Tailwind + Vite)
│   ├── src/
│   │   ├── bridge/rpcClient.ts        # 唯一与 C++ 通信的协议客户端
│   │   ├── views/PillView.ts          # 悬浮胶囊视图 (亮态 / 45% 变暗态)
│   │   ├── views/CardView.ts          # ≤200字慵懒风知识卡片视图
│   │   └── views/SettingsView.ts      # Anthropic 配置 / SearXNG 可选源 / Prompt / 足迹面板
│   └── dist/                          # 构建产物供 WebView 本地安全加载
├── include/dailycard/                 # 跨模块公开契约头文件 (仅含值类型与纯虚接口!)
│   ├── common/                        # Result<T>, Error, CancelToken
│   ├── domain/                        # 纯业务实体、值对象及 L3 服务接口
│   ├── ports/                         # [L3 端口] ICardRepository, ISeedCardLoader, ILlmClient, IWebSearchEngine...
│   └── pal/                           # [L6 契约] IWindowSurface, IWebViewHost, ISystemTray, IHttpClient...
├── src/
│   ├── domain/                        # [L3] 纯 C++17 核心业务实现 (dc_domain)
│   ├── presentation/                  # [L2] IPC 路由与多窗口编排实现 (dc_presentation)
│   ├── persistence/                   # [L4] SQLiteCpp 仓储、种子加载与模板存储实现 (dc_persistence)
│   ├── gateway/                       # [L5] Anthropic 协议、DDG/SearXNG 搜索与 Lexbor 提取 (dc_gateway)
│   ├── infra/                         # [L6] 跨平台通用设施: CprHttpClient, Spdlog, Scheduler (dc_infra)
│   ├── platform/                      # [L7] OS 原生适配层 (按系统条件编译其一)
│   │   ├── linux_x11/                 # 当前实现: GTK3+X11 透明窗、WebKit2GTK、AyatanaTray
│   │   └── win32/                     # Windows 11 原生窗口、WebView2、托盘与工作区路径
│   └── app/
│       └── main.cpp                   # [Composition Root] 唯一依赖注入组装与生命周期入口
└── tests/                             # 基于 GTest + GMock 的分层单元测试
```

### CMake Target 编译期防腐约束
- `dc_contracts`（`INTERFACE` 库）：仅暴露 `include/` 下的纯虚接口与纯值结构体。
- `dc_domain`（`STATIC` 库）：**仅链接** `PUBLIC dc_contracts`，不链接任何第三方库或平台库；一旦在业务层误引入 `<gtk/gtk.h>`、`<sqlite3.h>` 或 `<nlohmann/json.hpp>`，编译期直接报错阻断。
- `dc_presentation`、`dc_persistence`、`dc_gateway`、`dc_infra`、`dc_platform_linux` 各自独立编译为静态库且互不直接头文件引用，最终仅在 `dailycard_app` (`src/app/main.cpp`) 组装根中完成链接与依赖注入装配。
