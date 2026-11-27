# DailyCard 系统抽象层（PAL）与 Linux 平台适配详细设计方案

## 一、文档范围与跨平台隔离目标

本文档定义 **DailyCard** 下层系统适配架构的两大组成部分：
1. **L6 桌面与系统平台抽象层契约（PAL — `include/dailycard/pal/`）**：向上层（特别是 L2 `ShellCoordinator` 与 L4 数据层）提供与操作系统完全无关的纯虚 C++17 接口。
2. **L7 Linux 操作系统原生适配层（`src/platform/linux_x11/`）**：针对当前本机环境（**Ubuntu 22.04.5 LTS · GNOME X11 会话 · GTK 3.24 · WebKit2GTK 4.1 · Ayatana AppIndicator3**）的完整底层实现机制，以及顶层组装根（`src/app/main.cpp`）的装配规范。

### 跨平台物理隔离红线
- `include/dailycard/pal/*.hpp` **严禁出现任何平台专属类型或头文件**（不得出现 `GtkWidget*`、`WebKitWebView*`、`GdkMonitor*`、`HWND`、`HMENU` 等）。
- 所有 Linux 平台头文件（`<gtk/gtk.h>`、`<gdk/gdkx.h>`、`<X11/Xlib.h>`、`<webkit2/webkit2.h>`、`<libayatana-appindicator/app-indicator.h>`、`<sys/file.h>`、`<sys/un.h>`）**仅允许出现在 `src/platform/linux_x11/` 目录内部**。
- 未来移植至 Windows 时，只需新增平行目录 `src/platform/win32/` 实现完全相同的 `pal::I*` 纯虚接口，上层业务与编排代码无需改动一行。

```mermaid
flowchart TD
    subgraph Upper["上层调用方 (100% 平台无关)"]
        Coord["L2: ShellCoordinator & IpcRouter"]
        Persist["L4: Persistence & PromptStore"]
    end

    subgraph PAL["L6: PAL 纯虚抽象契约层 (include/dailycard/pal/)"]
        ILoop["IApplicationLoop & IMainThreadDispatcher"]
        IWin["IWindowManager & IWindowSurface"]
        IWeb["IWebViewHost"]
        ITray["ISystemTray"]
        IScr["IScreenMetrics"]
        IPath["IPlatformPaths & ISingleInstanceGuard"]
    end

    subgraph LinuxImpl["L7: Linux 本机原生适配层 (src/platform/linux_x11/)"]
        GtkLoop["GtkApplicationLoop (GTK Main + g_idle_add + Unix Signal)"]
        GtkWin["GtkX11WindowSurface (RGBA Visual + Frameless + KeepAbove + Stick)"]
        WkHost["WebKitGtkWebViewHost (webview + Shared WebContext + dailycard:// Scheme)"]
        AppInd["AyatanaAppIndicatorTray (libayatana-appindicator3 + GtkMenu)"]
        GdkScr["GdkScreenMetrics (gdk_monitor_get_workarea)"]
        XdgEnv["XdgPlatformPaths + FlockSocketSingleInstance"]
    end

    Coord --> ILoop
    Coord --> IWin
    Coord --> IWeb
    Coord --> ITray
    Coord --> IScr
    Persist --> IPath

    GtkLoop -. "实现" .-> ILoop
    GtkWin -. "实现" .-> IWin
    WkHost -. "实现" .-> IWeb
    AppInd -. "实现" .-> ITray
    GdkScr -. "实现" .-> IScr
    XdgEnv -. "实现" .-> IPath
```

---

## 二、L6 PAL 跨平台纯虚接口详细规格（`include/dailycard/pal/`）

### 1. 主事件循环与跨线程调度契约（`pal/i_application_loop.hpp`）
所有 GUI 窗口、WebView 与托盘接口**强制规定仅在主线程调用**。任何后台线程（如 `CuratorPipeline` 补货线程、`testLlmConnection` 探测线程、定时巡检线程）需更新 UI 时，必须经由 `IMainThreadDispatcher` 切回主线程。

```cpp
#pragma once
#include <functional>

namespace dailycard::pal {

class IMainThreadDispatcher {
public:
    virtual ~IMainThreadDispatcher() = default;
    // 线程安全：可从任意线程调用，将任务异步排入 GUI 主事件循环执行
    virtual void postToMain(std::function<void()> task) = 0;
    // 判断当前调用栈是否正处于 GUI 主线程
    virtual bool isMainThread() const noexcept = 0;
};

class IApplicationLoop {
public:
    virtual ~IApplicationLoop() = default;
    // 阻塞运行 GUI 主事件循环，直至调用 quit() 或收到系统终止信号
    virtual int run() = 0;
    // 请求优雅退出主循环（线程安全）
    virtual void quit() = 0;
    // 注册系统级退出信号回调（如 SIGINT / SIGTERM / 会话注销），用于提前触发 CancelSource
    virtual void setShutdownSignalHandler(std::function<void()> onSignal) = 0;
};

} // namespace dailycard::pal
```

### 2. 桌面屏幕度量契约（`pal/i_screen_metrics.hpp`）
```cpp
#pragma once

namespace dailycard::pal {

struct Rect {
    int x{0};
    int y{0};
    int width{0};
    int height{0};

    int right() const noexcept { return x + width; }
    int bottom() const noexcept { return y + height; }
};

class IScreenMetrics {
public:
    virtual ~IScreenMetrics() = default;
    // 返回主显示器扣除系统状态栏（如 Ubuntu GNOME Top Bar）与 Dock 后的真实可用工作区
    virtual Rect getPrimaryWorkArea() const = 0;
    // 返回包含指定点 (x, y) 的显示器可用工作区（支持多显示器拖拽防越界）
    virtual Rect getWorkAreaAtPoint(int x, int y) const = 0;
    // 返回逻辑缩放倍率（X11/GDK Scale Factor）
    virtual double getScaleFactor() const = 0;
};

} // namespace dailycard::pal
```

### 3. 多表面窗口与 WebView 宿主契约（`pal/i_window_system.hpp`）
明确区分三种表面角色（`FloatingPill`、`CardPopover`、`SettingsDialog`），由 `IWindowManager` 统一创建对应的窗口与绑定在其客户区内的 `IWebViewHost`：

```cpp
#pragma once
#include "dailycard/common/result.hpp"
#include "dailycard/pal/i_screen_metrics.hpp"
#include <functional>
#include <memory>
#include <string>

namespace dailycard::pal {

enum class SurfaceRole {
    FloatingPill,   // 无边框、RGBA 全透明、置顶、跳过任务栏与分页器、全工作区常驻
    CardPopover,    // 无边框、RGBA 全透明、置顶、跳过任务栏、支持失焦自动通知
    SettingsDialog  // 带系统原生标题栏与关闭按钮的标准可缩放窗口
};

struct WindowCreateSpec {
    SurfaceRole role{SurfaceRole::FloatingPill};
    std::string title;
    Rect initialBounds;
    bool resizable{false};
    bool visibleOnCreate{false};
};

class IWebViewHost {
public:
    virtual ~IWebViewHost() = default;

    // 加载前端单页打包产物的指定 Hash 路由，如 "#/pill"、"#/card"、"#/settings?tab=config"
    virtual VoidResult navigateToRoute(const std::string& hashRoute) = 0;

    // 绑定前端 window.dailycard_invoke(reqJson) 异步处理器
    // 注意：reply 回调是线程安全的（内部自动切回主线程调用 webview_return），允许后台任务异步返回；
    // 宿主实现必须持有自身 WebView 状态块的 std::weak_ptr，若窗口在后台执行期间已销毁或重建，迟到 reply 必须静默空操作丢弃
    using AsyncReplyFn = std::function<void(const std::string& responseJson)>;
    using RpcRequestHandler = std::function<void(const std::string& requestJson, AsyncReplyFn reply)>;
    virtual void bindAsyncRpc(RpcRequestHandler handler) = 0;

    // 向当前窗口前端主动推送事件：调用 window.__dailycard_on_event(eventJson)
    virtual void pushServerEvent(const std::string& eventJson) = 0;
};

class IWindowSurface {
public:
    virtual ~IWindowSurface() = default;

    virtual void show() = 0;
    virtual void hide() = 0;
    virtual void presentAndFocus() = 0; // 激活窗口并提升至前端（用于设置窗或点击展开卡片）
    virtual bool isVisible() const = 0;

    virtual void setPosition(int x, int y) = 0;
    virtual void moveBy(int dx, int dy) = 0;
    virtual Rect getBounds() const = 0;

    // 窗口失焦回调（用于 CardPopover 点击外部区域时自动收起）
    virtual void setFocusLostCallback(std::function<void()> onFocusLost) = 0;
    // 标准窗口点击系统关闭按钮回调（用于 SettingsDialog 关闭时优雅销毁实例回收内存）
    virtual void setCloseRequestedCallback(std::function<bool()> onCloseRequested) = 0;

    // 获取嵌入在该窗口内的 WebView 宿主接口
    virtual IWebViewHost& webView() = 0;
};

class IWindowManager {
public:
    virtual ~IWindowManager() = default;
    virtual Result<std::unique_ptr<IWindowSurface>> createSurface(const WindowCreateSpec& spec) = 0;
};

} // namespace dailycard::pal
```

### 4. 系统托盘契约（`pal/i_system_tray.hpp`）
```cpp
#pragma once
#include "dailycard/common/result.hpp"
#include <functional>
#include <string>
#include <vector>

namespace dailycard::pal {

enum class TrayIconState {
    Unchecked, // 暖珀提醒态图标
    CheckedIn  // 静默已完成态图标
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
    virtual VoidResult initialize(TrayIconState initialState, const std::string& tooltip) = 0;
    virtual void setIconState(TrayIconState state) = 0;
    virtual void setMenu(const std::vector<TrayMenuItem>& items) = 0;
    virtual void setMenuActionCallback(std::function<void(const std::string& itemId)> onTriggered) = 0;
};

} // namespace dailycard::pal
```

### 5. 系统路径、密钥保护与单实例契约（`pal/i_system_env.hpp`）
```cpp
#pragma once
#include "dailycard/common/result.hpp"
#include <filesystem>
#include <functional>
#include <string>

namespace dailycard::pal {

class IPlatformPaths {
public:
    virtual ~IPlatformPaths() = default;
    virtual std::filesystem::path configDir() const = 0;   // 配置文件与自定义 Prompt 目录
    virtual std::filesystem::path dataDir() const = 0;     // SQLite 数据库目录
    virtual std::filesystem::path cacheDir() const = 0;    // 滚动日志与临时缓存目录
    virtual std::filesystem::path resourceDir() const = 0; // 只读静态资源目录 (web-ui/dist, seed, icons)
    virtual VoidResult ensureDirectoriesExist() const = 0;
};

class ISingleInstanceGuard {
public:
    virtual ~ISingleInstanceGuard() = default;
    // 尝试获取当前桌面用户会话下的单实例锁；
    // 若返回 false，说明已有实例正在运行，内部自动向主实例发送唤醒指令后由调用方直接退出进程
    virtual Result<bool> tryAcquirePrimaryInstance() = 0;
    // 主实例注册：当用户再次执行二进制程序时触发（如自动展开今日卡片）
    virtual void setSecondaryLaunchCallback(std::function<void()> onActivateRequested) = 0;
};

class ISecretObfuscator {
public:
    virtual ~ISecretObfuscator() = default;
    virtual Result<std::string> protect(const std::string& plainText) const = 0;
    virtual Result<std::string> unprotect(const std::string& cipherText) const = 0;
};

} // namespace dailycard::pal
```

---

## 三、L7 Linux 原生适配层实现机制详解（`src/platform/linux_x11/`）

本节详细阐述针对 **Ubuntu 22.04 GNOME (X11)** 桌面环境的各项底层实现细节与防坑设计。

### 1. `GtkApplicationLoop` 与 `GlibMainThreadDispatcher`
- **主线程标识记录**：初始化调用 `gtk_init(&argc, &argv)` 时保存 `mainThreadId_ = std::this_thread::get_id()`。
- **零竞争跨线程投递**：
  - `postToMain(task)` 将 `std::function<void()>` 堆分配包装进小结构体，调用 GLib 线程安全原语 `g_idle_add_full(G_PRIORITY_DEFAULT, sourceFunc, payload, destroyNotify)`；
  - `sourceFunc` 在 GTK 主事件循环下一帧执行 `task()` 并返回 `G_SOURCE_REMOVE`，`destroyNotify` 负责异常安全释放堆对象。
- **Unix 信号安全捕获**：使用 GLib 原生 `g_unix_signal_add(SIGINT, ...)` 与 `g_unix_signal_add(SIGTERM, ...)` 将异步 POSIX 信号安全桥接为主线程回调，先触发 `onSignal()`（取消进行中的 `cpr` 请求并刷写日志），再调用 `gtk_main_quit()`。

### 2. `GtkX11WindowSurface`：无边框置顶 RGBA 透明窗与防闪烁机制

#### （1）Linux GTK3 + WebKit2GTK 真透明四步初始化
在 GNOME Mutter (X11) 合成器下，要使胶囊与圆角卡片四周完全透明且不留灰黑底框，创建窗口时严格按顺序执行：
1. **绑定 RGBA Visual**：通过 `gtk_widget_get_screen(window)` 获取 `GdkScreen*`，调用 `gdk_screen_get_rgba_visual(screen)` 获取 32-bit Alpha 视觉通道并 `gtk_widget_set_visual(window, visual)`（必须在 `gtk_widget_realize` 之前执行）。
2. **关闭窗口默认背景擦除**：设置 `gtk_widget_set_app_paintable(window, TRUE)`，连接 `draw` 信号使用 Cairo `CAIRO_OPERATOR_SOURCE` 填充 `(0, 0, 0, 0)` 全透明像素。
3. **WebKit 画布透明**：对内部 `WebKitWebView*` 实例调用 `GdkRGBA transparent{0.0, 0.0, 0.0, 0.0}; webkit_web_view_set_background_color(webkitView, &transparent);`。
4. **窗口管理器角色与层级 Hints**（针对 `FloatingPill` 与 `CardPopover`）：
   - `gtk_window_set_decorated(GTK_WINDOW(win), FALSE)`（去除系统标题栏与边框）；
   - `gtk_window_set_keep_above(GTK_WINDOW(win), TRUE)`（常驻普通应用窗口上方）；
   - `gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE)`（不在 Dock / 任务栏占用图标）；
   - `gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE)`（不在 `Alt+Tab` 与工作区缩略图中出现）；
   - `FloatingPill` 额外调用 `gtk_window_stick(GTK_WINDOW(win))`（切换虚拟桌面工作区时始终固定在右上角跟随）；
   - `FloatingPill` 设置 `gtk_window_set_accept_focus(GTK_WINDOW(win), FALSE)`：**极其关键的体验细节**——点击右上角悬浮窗时**不抢夺用户当前正在编码的 IDE / 终端输入焦点**；仅当展开 `CardPopover` 需要响应 `Esc` 键或打开 `SettingsDialog` 时才接收焦点。

#### （2）`CardPopover` 失焦收起竞态消除
在 X11 下，当 `CardPopover` 处于展开态而用户再次点击 `FloatingPill` 试图关闭卡片时，若无保护，会先触发 `CardPopover` 的 `focus-out-event`（把卡片关掉），紧接着又触发 `FloatingPill` 的点击事件 `toggleCard`（把刚关掉的卡片再次打开！）。
- **防抖消竞态设计**：`GtkX11WindowSurface` 监听到 `focus-out-event` 时，记录失焦时间戳并延迟 `80ms` 通过 `g_timeout_add` 通知 `onFocusLost`；若在这 `80ms` 窗口期内 `FloatingPill` 已经处理了点击切换指令，则自动忽略本次失焦回调，彻底杜绝“点胶囊收不回卡片”的经典桌面 Bug。

### 3. `WebKitGtkWebViewHost`：共享上下文、自定义协议与异步 IPC

#### （1）共享 `WebKitWebContext` 与自定义 `dailycard://` URI Scheme
若直接通过 `file:///.../dist/index.html` 加载 Vite 构建的 ES Module 产物，现代 `WebKit2GTK 4.1` 会因本地文件同源策略拦截跨文件静态资源。为此，在 `GtkX11WindowManager` 初始化时创建全局唯一的 `WebKitWebContext*` 并注册自定义安全协议 **`dailycard://`**：
1. 调用 `webkit_web_context_register_uri_scheme(ctx, "dailycard", uriSchemeCallback, resourceRootDir, nullptr)`，并在 `WebKitSecurityManager` 中将 `"dailycard"` 标记为 `cors-enabled` 本地安全协议；
2. 当请求 `dailycard://app/index.html` 或 `dailycard://app/assets/index-*.js` 时，`uriSchemeCallback` 对路径执行严格规范化（`std::filesystem::weakly_canonical`，校验前缀防路径穿越 `..`），根据扩展名匹配 MIME（`.html` → `text/html; charset=utf-8`、`.js` → `text/javascript`、`.css` → `text/css`、`.svg` → `image/svg+xml`），通过 `GMemoryInputStream` 零延迟喂给 `webkit_uri_scheme_request_finish`；
3. **跨平台对等性**：未来 Windows `Edge WebView2` 侧直接使用官方原生 API `SetVirtualHostNameToFolderMapping(L"app.dailycard.local", distDir, ...)`，前端 `web-ui/dist/` 代码无需任何修改。

#### （2）基于 `webview/webview` 的异步 RPC 桥接
- 利用 `webview` 单头文件库的 `webview::webview`（传入已配置好 RGBA 透明通道与共享 `WebKitWebContext` 的 `GtkWindow*` 句柄）；
- 调用 `w.bind("dailycard_invoke", ...)`（底层基于 `WebKitUserContentManager` 的 `script-message-received` 与注入脚本）：
  - 每次前端发起调用携带唯一 `seq` ID；
  - `WebKitGtkWebViewHost` 将 `[weakState, seq]`（通过 `std::weak_ptr` 指向当前实例生命周期控制块）封装进线程安全的 `AsyncReplyFn`：当业务在后台线程完成（如 `settings.testConnection`）调用 `reply(respJson)` 时，内部通过 `IMainThreadDispatcher::postToMain` 回到 GTK 主线程，先检查 `auto state = weakState.lock()` 确认原窗口与 WebView 实例仍然存活，随后才调用 `w.resolve(seq, 0, respJson)` 唤醒前端 `Promise`；若原窗口已被关闭销毁则安全忽略。

### 4. `AyatanaAppIndicatorTray`：Ubuntu GNOME 原生系统托盘
针对本机已验证安装的 `libayatana-appindicator3-dev (0.5.90)` 与 `gnome-shell-extension-appindicator`：
1. 调用 `app_indicator_new("com.dailycard.desktop", "dailycard-unchecked", APP_INDICATOR_CATEGORY_APPLICATION_STATUS)`；
2. 调用 `app_indicator_set_icon_theme_path(indicator_, iconsDir.c_str())` 指向 `resources/icons/`（内置 `dailycard-unchecked.svg` 暖珀点图标与 `dailycard-checked.svg` 静默灰绿勾图标）；
3. 调用 `app_indicator_set_status(indicator_, APP_INDICATOR_STATUS_ACTIVE)`；
4. **GNOME AppIndicator 规范约束**：AppIndicator 协议规定必须关联一个非空 `GtkMenu*` 才会在顶栏渲染图标。`setMenu(items)` 每次重建轻量的 `GtkMenu`（遍历 `TrayMenuItem` 创建 `gtk_menu_item_new_with_label` 或 `gtk_separator_menu_item_new`），连接 `activate` 信号回调 `onTriggered(itemId)`，最后调用 `gtk_widget_show_all(menu)` 与 `app_indicator_set_menu(indicator_, GTK_MENU(menu))`。

### 5. `GdkScreenMetrics`：扣除 Ubuntu 顶栏与 Dock 的精确工作区
- 调用 `gdk_display_get_default()` → `gdk_display_get_primary_monitor(display)`（若主屏未标记则回退至 `gdk_display_get_monitor(display, 0)`）；
- 调用 **`gdk_monitor_get_workarea(monitor, &gdkRect)`**（注意：绝不使用 `gdk_monitor_get_geometry`，因为 `geometry` 包含顶部 `28px` GNOME 顶栏与左侧 `64px` Ubuntu Dock，使用 `workarea` 可天然避开系统栏遮挡！）。

### 6. `XdgPlatformPaths` 与 `FlockSocketSingleInstance`
- **XDG 标准目录映射**：
  - `configDir()`：优先 `$XDG_CONFIG_HOME/dailyCard`，未设置则 `~/.config/dailyCard`；
  - `dataDir()`：优先 `$XDG_DATA_HOME/dailyCard`，未设置则 `~/.local/share/dailyCard`；
  - `cacheDir()`：优先 `$XDG_CACHE_HOME/dailyCard`，未设置则 `~/.cache/dailyCard`；
  - `resourceDir()`：按优先级探测环境变量 `$DAILYCARD_RESOURCE_DIR` → 可执行文件同级 `../share/dailyCard/resources` → 开发树编译期注入路径。
- **单实例排他锁与二次启动唤醒**：
  - 锁文件路径：`$XDG_RUNTIME_DIR/dailycard.lock`（若环境变量为空则回退 `/tmp/dailycard-<uid>.lock`），使用 `open(..., O_CREAT | O_RDWR, 0600)` + `flock(fd, LOCK_EX | LOCK_NB)`（进程崩溃时内核自动释放文件锁，永不残留死锁文件！）；
  - 唤醒通道：主实例同时绑定同目录下的 Unix Domain Socket（`$XDG_RUNTIME_DIR/dailycard.sock`）并通过 `g_io_add_watch` 挂载到 GLib 主循环；若用户再次运行 `dailycard`，新进程检测到 `flock` 返回 `EWOULDBLOCK`，立即连接该 `.sock` 发送 `"ACTIVATE\n"` 后返回 `0` 退出，主实例收到后自动从托盘恢复悬浮窗并展开今日知识卡片。

---

## 四、应用组装根（Composition Root）生命周期时序

`src/app/main.cpp` 是全工程唯一引用各层具体实现类构造函数的装配入口：

```mermaid
sequenceDiagram
    autonumber
    participant Main as "app/main.cpp (Composition Root)"
    participant Guard as "L7: FlockSingleInstance"
    participant Paths as "L7: XdgPlatformPaths"
    participant Infra as "L6: Spdlog + Cpr + Scheduler"
    participant Domain as "L3: DailyCardService"
    participant Coord as "L2: ShellCoordinator"
    participant Gtk as "L7: GtkApplicationLoop"

    Main->>Paths: ensureDirectoriesExist()
    Main->>Guard: tryAcquirePrimaryInstance()
    alt 已有实例运行
        Guard-->>Main: 已发送 ACTIVATE 给主实例，返回 false
        Main-->>Main: return 0 正常退出
    end
    Main->>Gtk: 初始化 GTK 主循环与 GlibMainThreadDispatcher
    Main->>Infra: 初始化异步滚动日志、CprHttpClient、后台定时线程池
    Main->>Domain: 注入 L4 SQLite 仓储群 + SeedLoader + L5 Anthropic/Search/Lexbor 网关
    Main->>Domain: initialize() (建表迁移 / 冷启动导入 9 张种子卡 / 对齐 13:30 周期)
    Main->>Coord: 注入 Domain 服务 + L7 WindowManager / Tray / ScreenMetrics
    Coord->>Coord: 创建 PillSurface(#/pill) + 预热隐藏 CardSurface(#/card) + 初始化托盘
    Main->>Gtk: run() 进入主事件循环
    Note over Gtk,Domain: 运行期：响应用户打卡 / 13:30 周期唤醒 / 低水位后台抓取补货
    Gtk-->>Main: 收到退出菜单或 SIGTERM，触发 CancelSource.cancel()
    Main->>Infra: scheduler.shutdown() 等待后台任务安全收尾并刷盘 SQLite WAL
```

---

## 五、Linux CMake 构建依赖与向 Windows 迁移对照清单

### 1. `src/platform/linux_x11/CMakeLists.txt` 系统依赖规格
```cmake
find_package(PkgConfig REQUIRED)
find_package(X11 REQUIRED)

pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
pkg_check_modules(WEBKIT2GTK REQUIRED IMPORTED_TARGET webkit2gtk-4.1)
pkg_check_modules(APPINDICATOR REQUIRED IMPORTED_TARGET ayatana-appindicator3-0.1)

add_library(dc_platform_linux STATIC
    gtk_application_loop.cpp
    gtk_x11_window_surface.cpp
    webkit_gtk_webview_host.cpp
    ayatana_system_tray.cpp
    gdk_screen_metrics.cpp
    xdg_platform_paths.cpp
    flock_single_instance.cpp
    local_secret_obfuscator.cpp
)

target_link_libraries(dc_platform_linux
    PUBLIC  dc_contracts          # 仅对外暴露 include/dailycard/pal/*.hpp 纯虚契约
    PRIVATE webview::core         # Header-only 封装隐藏在 .cpp 内部
            PkgConfig::GTK3
            PkgConfig::WEBKIT2GTK
            PkgConfig::APPINDICATOR
            X11::X11
)
```

### 2. 后续向 Windows 平台迁移的 1:1 替换核对表
未来迁移至 Windows 时，`dc_domain`、`dc_presentation`、`dc_persistence`、`dc_gateway`、`dc_infra` 与 `web-ui` **全部保持原封不动**，仅需新建 `src/platform/win32/` 实现以下 8 个对等源文件：

| PAL 抽象契约 | Linux 实现文件 (`platform/linux_x11/`) | Windows 迁移对应实现 (`platform/win32/`) |
| :--- | :--- | :--- |
| `IApplicationLoop` / `IMainThreadDispatcher` | `gtk_application_loop.cpp` (`gtk_main` + `g_idle_add`) | `win32_application_loop.cpp` (`GetMessageW` + 自定义消息 `WM_APP_POST_TASK`) |
| `IWindowManager` / `IWindowSurface` | `gtk_x11_window_surface.cpp` (`GtkWindow` RGBA + EWMH) | `win32_window_surface.cpp` (`CreateWindowExW` `WS_POPUP \| WS_EX_TOPMOST \| WS_EX_TOOLWINDOW`) |
| `IWebViewHost` | `webkit_gtk_webview_host.cpp` (`WebKit2GTK` + `dailycard://`) | `edge_webview2_host.cpp` (`Edge WebView2` + `SetVirtualHostNameToFolderMapping`) |
| `ISystemTray` | `ayatana_system_tray.cpp` (`libayatana-appindicator3`) | `win32_system_tray.cpp` (`Shell_NotifyIconW` + `CreatePopupMenu`) |
| `IScreenMetrics` | `gdk_screen_metrics.cpp` (`gdk_monitor_get_workarea`) | `win32_screen_metrics.cpp` (`MonitorFromPoint` + `GetMonitorInfoW`) |
| `IPlatformPaths` | `xdg_platform_paths.cpp` (`~/.config`, `~/.local/share`) | `win32_known_folder_paths.cpp` (`SHGetKnownFolderPath`) |
| `ISingleInstanceGuard` | `flock_single_instance.cpp` (`flock` + Unix Socket) | `win32_mutex_instance.cpp` (`CreateMutexW` + Named Pipe / `WM_COPYDATA`) |
| `ISecretObfuscator` | `local_secret_obfuscator.cpp` | `win32_dpapi_secret.cpp` (`CryptProtectData` / `CryptUnprotectData`) |
