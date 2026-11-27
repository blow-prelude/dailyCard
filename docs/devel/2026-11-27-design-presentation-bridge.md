# 表现桥接与多窗口编排层设计方案（L2 Presentation）

## 1. 模块定位与职责边界

本模块对应架构分层中的 **L2 表现桥接与编排层**（`include/dailycard/presentation/` 与 `src/presentation/`），位于 L1 前端视图层（`web-ui/`）与 L3 核心业务领域层、L4 显示偏好存储、L6 PAL 桌面宿主契约之间，承担多窗口表面状态管理、单调有序快照合成与 IPC 编解码职责。

| 组件类名 | 核心职责边界 | 严禁越界行为 |
| :--- | :--- | :--- |
| `JsonIpcRouter` | 校验并解析前端 JSON-RPC 请求信封，执行主线程同步路由或绑定表面生命周期的后台异步任务 | 严禁把 `nlohmann/json` 暴露到公开头文件；严禁在路由层掺杂打卡周期/水位算法 |
| `ViewModelSerializer` | 将 `domain::DomainSnapshot` + L2 壳层窗口状态（`cardVisible`、`minimizedToTray`、`stateVersion`）合成为前端 `ShellSnapshot` DTO，完成双向映射 | 不做任何业务状态计算 |
| `ShellCoordinator` | 持有三窗口表面状态与单调递增 `stateVersion_`，编排窗口显隐、屏幕边缘避让定位、拖拽防抖落盘、窗口关闭异步取消及系统托盘联动 | **零 OS 原生头文件依赖**（仅调用 `pal::*` 与 `ports::IShellPreferencesStore` 纯虚接口） |

```mermaid
flowchart TD
    UI_Pill["L1: #/pill 视图"]
    UI_Card["L1: #/card 视图"]
    UI_Set["L1: #/settings 视图"]

    subgraph L2["L2 表现桥接与编排层 (src/presentation/)"]
        Router["JsonIpcRouter\n(入参边界校验 + 表面级异步取消守卫)"]
        Mapper["ViewModelSerializer\n(DomainSnapshot + ShellUiState -> JSON DTO)"]
        Coord["ShellCoordinator\n(持有窗口显隐/像素状态 + 单调 stateVersion)"]
    end

    L3["L3: IDailyCardService / ISettingsService / IPromptService / IHistoryService"]
    Pref["L4: IShellPreferencesStore (像素偏移与托盘偏好)"]
    PAL["L6 PAL: IWindowManager / ISystemTray / IScreenMetrics / IMainThreadDispatcher"]

    UI_Pill <-- "bindAsyncRpc / pushServerEvent" --> Router
    UI_Card <-- "bindAsyncRpc / pushServerEvent" --> Router
    UI_Set <-- "bindAsyncRpc / pushServerEvent" --> Router

    Router --> Mapper
    Router --> L3
    Router --> Coord
    Coord --> L3
    Coord --> Pref
    Coord --> PAL
    L3 -. "onDomainSnapshotUpdated / onDailyCycleRollover" .-> Coord
```

---

## 2. 公开接口契约设计（`include/dailycard/presentation/` & `ports/i_shell_preferences_store.hpp`）

```cpp
// include/dailycard/ports/i_shell_preferences_store.hpp
#pragma once
#include "dailycard/common/result.hpp"

namespace dailycard::ports {

struct ShellPreferences {
    int pillOffsetRight{24};   // 距可用工作区右边缘像素
    int pillOffsetTop{48};     // 距可用工作区顶边缘像素
    bool minimizedToTray{false};
};

class IShellPreferencesStore {
public:
    virtual ~IShellPreferencesStore() = default;
    virtual Result<ShellPreferences> loadPreferences() = 0;
    virtual VoidResult savePreferences(const ShellPreferences& prefs) = 0;
};

} // namespace dailycard::ports
```

```cpp
// include/dailycard/presentation/i_shell_controller.hpp
#pragma once
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"

namespace dailycard::presentation {

struct ShellViewState {
    std::uint64_t stateVersion{0}; // L2 主线程单调递增快照版本号
    domain::DomainSnapshot domain;
    bool minimizedToTray{false};
    bool cardVisible{false};
};

class IShellController {
public:
    virtual ~IShellController() = default;
    IShellController(const IShellController&) = delete;
    IShellController& operator=(const IShellController&) = delete;

    // 启动桌面壳层：加载壳层偏好、创建胶囊窗与预热卡片窗、初始化系统托盘并绑定 IPC 路由
    virtual VoidResult start() = 0;

    // 供 IPC 读取或变更壳层状态（均在 GUI 主线程串行执行并递增 stateVersion）
    virtual Result<ShellViewState> getShellState() const = 0;
    virtual Result<ShellViewState> toggleCardVisible() = 0;
    virtual Result<ShellViewState> setCardVisible(bool visible) = 0;
    virtual Result<ShellViewState> setMinimizedToTray(
        bool minimized, std::optional<bool> openCardOnRestore = std::nullopt) = 0;
    virtual Result<ShellViewState> applyDomainUpdate(const domain::DomainSnapshot& domainSnap,
                                                     std::optional<bool> forceCardVisible = std::nullopt) = 0;

    // 响应二次启动唤醒指令（从托盘恢复悬浮窗并展开今日卡片）
    virtual void activatePrimaryView() = 0;

    // 打开或聚焦设置与学习足迹窗口，并定位至指定页签
    virtual VoidResult openSettingsSurface(domain::SettingsTab tab) = 0;

    // 增量移动右上角悬浮胶囊窗口（联动更新卡片弹窗位置并 500ms 防抖保存偏移坐标）
    virtual void movePillBy(int dx, int dy) = 0;

    // 优雅关闭所有活跃窗口表面并取消全部在途窗口级异步请求
    virtual void shutdown() = 0;

protected:
    IShellController() = default;
};

} // namespace dailycard::presentation
```

---

## 3. 快照串行化协议与窗口关闭异步回复安全设计

### 3.1 后台快照与 RPC 响应的单调串行化规则
为彻底消除“后台巡检/补货旧快照经 `postToMain` 迟到，覆盖刚完成的关窗或打卡状态”竞态，建立三层串行化闭环：
1. **L3 领域序号防倒退（`domainRevision`）**：
   - `DailyCardService` 在内部互斥锁保护下为每次生成的 `DomainSnapshot` 分配严格递增的 `domainRevision`；
   - `ShellCoordinator` 在主线程收到后台投递的 `onDomainSnapshotUpdated(snap)` 时，若 `snap.domainRevision < currentDomainSnap_.domainRevision`（说明主线程同步 RPC 已经拿到了更新的领域快照），直接忽略该过期的后台事件，仅保留 `onDailyCycleRollover` 的托盘唤醒语义。
2. **L2 主线程统一合成与单调版本（`stateVersion`）**：
   - 所有窗口状态变更（`toggleCard`、`hideCard`、`minimizeToTray`、`checkInAndClose` 置 `cardVisible = false`）以及采纳的新 `DomainSnapshot` **全部在 GUI 主线程串行合流**；
   - 每次合成新 `ShellViewState` 时递增 `++stateVersion_`，同步更新原生窗口可见性与系统托盘，向所有已挂载表面广播 `shell.stateUpdated`（携带该 `stateVersion`），并将同一份带 `stateVersion` 的 `ShellSnapshot` DTO 作为当前 RPC 返回值发回调用方。
3. **L1 前端 `AppStore` 版本守卫**：
   - `web-ui/src/contracts/ipc.ts` 的 `ShellSnapshot` 包含 `stateVersion?: number`；
   - `AppStore.updateSnapshot(next)` 检查：若当前已有快照且 `next.stateVersion < current.stateVersion`，直接丢弃过期快照，确保无论 IPC `Promise` 解析与 `shell.stateUpdated` 事件谁先到达 DOM，UI 永远单调收敛至最新状态。

### 3.2 设置窗口关闭后的异步回复取消与生命周期守卫
针对 `settings.testConnection` 等后台耗时请求在 `SettingsDialog` 关闭销毁或重建后的悬垂回调问题，实行双层防护：
1. **L2 表面会话级取消与实例核验（`SurfaceRpcSession`）**：
   - 每次创建窗口表面（尤其是懒加载的 `settingsSurface_`）时，配套创建一个 `std::shared_ptr<SurfaceRpcSession>`，内含独立的 `CancelSource cancelSource`、`std::atomic<bool> alive{true}` 及表面代次令牌；
   - 当该表面发起后台异步 RPC（如 `settings.testConnection`）时：
     - 将 `CancelToken::combine(appCancelToken_, session->cancelSource.token())` 传入 `ISettingsService::testConnection`，一旦用户点击关闭设置窗，先调用 `session->alive.store(false)` 与 `session->cancelSource.cancel()` 立即中断底层 `cpr` 网络连接，再销毁 `settingsSurface_`；
     - 后台任务完成切回主线程（`IMainThreadDispatcher::postToMain`）准备调用 `reply(respJson)` 前，必须核验 `session->alive.load()` 为真且当前 `ShellCoordinator` 持有的活跃表面会话指针仍等于原 `session`（即便用户关窗后立刻重新打开了一个新的设置窗，旧会话的迟到回复也会被精准丢弃，绝不串扰新窗口或触碰已释放的 WebView）。
2. **L6/L7 PAL 宿主弱引用兜底**：
   - `pal::IWebViewHost::bindAsyncRpc` 契约明确规定：宿主实现生成的 `AsyncReplyFn` 内部持有自身 WebView 状态块的 `std::weak_ptr`，在主线程回调时若检测到原 `IWebViewHost` 实例已析构则静默空操作返回。

---

## 4. `JsonIpcRouter` 协议校验与路由规格

### 4.1 入参边界校验规范
1. 调用无异常解析 `nlohmann::json::parse(rawJson, nullptr, false)`；语法损坏立即返回标准错误信封 `{"id": "", "ok": false, "error": {"code": "InvalidArgument", "message": "Malformed JSON"}}`。
2. 校验顶层必须为 Object，且包含字符串 `id`、非空字符串 `method` 以及对象类型的 `params`。
3. 按具体 `method` 校验必填参数类型与取值范围。
4. 将返回结果统一封装为 `{"id": reqId, "ok": true, "data": ...}` 或 `{"id": reqId, "ok": false, "error": {"code": errorCodeName(err.code), "message": err.message}}`。

### 4.2 全量 RPC 方法路由与线程分流字典

与前端 `web-ui/src/contracts/ipc.ts` 严格映射：

| 前端 RPC `method` | 入参校验项 | 目标调用链 | 线程模型 |
| :--- | :--- | :--- | :--- |
| `shell.getSnapshot` | 无 | `IShellController::getShellState()` | 主线程同步快返 |
| `shell.toggleCard` | 无 | `IShellController::toggleCardVisible()` | 主线程同步快返 |
| `shell.hideCard` | 无 | `IShellController::setCardVisible(false)` | 主线程同步快返 |
| `shell.minimizeToTray` | 无 | `IShellController::setMinimizedToTray(true)` | 主线程同步快返 |
| `shell.restoreFromTray` | 可选 `bool openCard` | `IShellController::setMinimizedToTray(false, openCard)`| 主线程同步快返 |
| `shell.movePillBy` | 必填 `int dx, dy` | `IShellController::movePillBy(dx, dy)` | 主线程直改窗口坐标 |
| `shell.openSettings` | 可选 `tab` 枚举字符串 | `IShellController::openSettingsSurface(tab)` | 主线程懒加载窗口 |
| `card.markKnown` | 必填非空 `cardId` | `IDailyCardService::markCardKnown` → `applyDomainUpdate` | 主线程 SQLite 微事务 |
| `card.nextWithCheckIn` | 必填非空 `cardId` | `IDailyCardService::consumeCardWithCheckIn` → `applyDomainUpdate` | 主线程 SQLite 微事务 |
| `card.checkInAndClose` | 必填非空 `cardId` | `IDailyCardService::consumeCardWithCheckIn` → `applyDomainUpdate(..., false)` | 主线程 SQLite 微事务 |
| `buffer.triggerReplenish`| 无 | `IDailyCardService::triggerReplenish` → `applyDomainUpdate` | 内部异步投递线程池 |
| `settings.get` | 无 | `ISettingsService::getSettings()` | 主线程同步快返 |
| `settings.save` | 校验 `AppSettingsDto` 字段类型 | `ISettingsService::saveSettings`（自动刷新领域状态与补货） | 主线程同步快返 |
| `settings.testConnection`| 必填 `baseUrl, apiKey, model` | `ITaskScheduler::postBackground` + `SurfaceRpcSession` 守卫 | **后台线程执行，主线程校验会话后异步 `reply`** |
| `prompt.get` | 无 | `IPromptService::getPrompt()` | 主线程读小文件 |
| `prompt.save` | 必填字符串 `content` | `IPromptService::savePrompt(content)` | 主线程写小文件 |
| `prompt.resetDefault` | 无 | `IPromptService::resetDefaultPrompt()` | 主线程删除覆盖文件 |
| `history.list` | 可选 `query, domain, reason` | `IHistoryService::listHistory(filter)` | 主线程索引查询 |
| `history.restoreCard` | 必填非空 `cardId` | `IHistoryService::restoreCard` → `applyDomainUpdate` | 主线程 SQLite 微事务 |

---

## 5. `ShellCoordinator` 多表面几何定位设计

设当前显示器可用工作区（扣除系统顶栏与 Dock）为 `W = {wx, wy, ww, wh}`：
1. **胶囊位置计算（右/顶相对偏移锚定）**：
   - `pillX = clamp(W.right() - 168 - prefs.pillOffsetRight, W.x + 4, W.right() - 168 - 4)`
   - `pillY = clamp(W.y + prefs.pillOffsetTop, W.y + 4, W.bottom() - 52 - 4)`
2. **卡片弹窗跟随与上下翻转算法**：
   - `cardX = clamp(pillX + 168 - 456, W.x + 8, W.right() - 456 - 8)`
   - 默认置于胶囊正下方 `4px`：`cardY = pillY + 52 + 4`；若 `cardY + 336 > W.bottom() - 8` 则向上翻折为 `max(W.y + 8, pillY - 336 - 4)`。
3. **拖拽防抖持久化**：`movePillBy(dx, dy)` 即时移动窗口并更新内存 `prefs_`，通过 `ITaskScheduler::cancelTimer` + `scheduleAfter(500ms, ...)` 防抖调用 `IShellPreferencesStore::savePreferences`。

---

## 6. CMake 模块边界与单元测试要点

- **CMake 目标**：`dc_presentation`（`STATIC` 库）
  - `PUBLIC` 依赖：`dc_contracts`
  - `PRIVATE` 依赖：`nlohmann_json::nlohmann_json`
- **单元测试覆盖**：
  - 测试 `JsonIpcRouter` 全部 19 个方法的编解码与参数边界校验；
  - 测试 `settings.testConnection` 执行期间关闭或重建设置窗口时，`CancelToken` 被立即触发且迟到回复被安全丢弃；
  - 测试乱序 `domainRevision` 后台事件被 `ShellCoordinator` 过滤，以及 `stateVersion` 单调递增保证关窗/打卡不被旧快照回退；
  - 测试多分辨率四角边缘防裁剪、底部向上翻折及周期翻转托盘自动唤醒。
