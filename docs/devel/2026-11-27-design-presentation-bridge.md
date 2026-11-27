# 表现桥接与多窗口编排层设计方案（L2 Presentation）

## 1. 模块定位与职责边界

本模块对应架构分层中的 **L2 表现桥接与编排层**（`include/dailycard/presentation/` 与 `src/presentation/`），位于 L1 前端视图层（`web-ui/`）与 L3 核心业务领域层、L6 PAL 桌面宿主契约之间，承担承上启下的胶水编排职责。

| 组件类名 | 核心职责边界 | 严禁越界行为 |
| :--- | :--- | :--- |
| `JsonIpcRouter` | 校验并解析前端发来的 JSON-RPC 请求信封，路由至 L3 应用服务或 `ShellCoordinator`，封装响应 JSON 或错误码 | 严禁把 `nlohmann/json` 暴露到公开头文件；严禁在路由层掺杂打卡/补货业务规则 |
| `ViewModelSerializer` | 在 `domain::ShellSnapshot` / `AppSettings` 等领域纯值对象与前端 DTO JSON 之间执行双向无损映射 | 不做任何业务状态计算，仅做字段命名与枚举字符串转换 |
| `ShellCoordinator` | 管理 `PillSurface`、`CardSurface`、`SettingsSurface` 三窗口表面的生命周期、屏幕边缘避让定位、拖拽防抖落盘及系统托盘状态联动 | **零 OS 原生头文件依赖**（仅调用 `pal::IWindowManager`、`ISystemTray`、`IScreenMetrics`、`IMainThreadDispatcher` 纯虚接口） |

```mermaid
flowchart TD
    UI_Pill["L1: #/pill 视图"]
    UI_Card["L1: #/card 视图"]
    UI_Set["L1: #/settings 视图"]

    subgraph L2["L2 表现桥接与编排层 (src/presentation/)"]
        Router["JsonIpcRouter\n(入参边界校验 + 同步/异步分流)"]
        Mapper["ViewModelSerializer\n(Domain Struct <-> JSON DTO)"]
        Coord["ShellCoordinator\n(实现 IDomainEventListener)"]
    end

    L3["L3: IDailyCardService / ISettingsService / IPromptService / IHistoryService"]
    PAL["L6 PAL: IWindowManager / ISystemTray / IScreenMetrics / IMainThreadDispatcher"]

    UI_Pill <-- "bindAsyncRpc / pushServerEvent" --> Router
    UI_Card <-- "bindAsyncRpc / pushServerEvent" --> Router
    UI_Set <-- "bindAsyncRpc / pushServerEvent" --> Router

    Router --> Mapper
    Router --> L3
    Router --> Coord
    Coord --> L3
    Coord --> PAL
    L3 -. "onShellSnapshotUpdated / onDailyCycleRollover" .-> Coord
```

---

## 2. 公开接口契约设计（`include/dailycard/presentation/`）

公开头文件仅服务于 `src/app/main.cpp` 组装根启动装配，保持极简纯虚契约：

```cpp
// include/dailycard/presentation/i_shell_controller.hpp
#pragma once
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <string>

namespace dailycard::presentation {

class IShellController {
public:
    virtual ~IShellController() = default;
    IShellController(const IShellController&) = delete;
    IShellController& operator=(const IShellController&) = delete;

    // 启动桌面壳层：创建常驻胶囊窗、预热隐藏卡片弹窗、初始化系统托盘并绑定 IPC 路由
    virtual VoidResult start() = 0;

    // 响应二次启动唤醒指令（如用户重复双击应用图标时，恢复悬浮窗并展开今日卡片）
    virtual void activatePrimaryView() = 0;

    // 打开或聚焦设置与学习足迹窗口，并定位至指定页签
    virtual VoidResult openSettingsSurface(domain::SettingsTab tab) = 0;

    // 增量移动右上角悬浮胶囊窗口（同时联动更新卡片弹窗位置并防抖保存偏移坐标）
    virtual void movePillBy(int dx, int dy) = 0;

    // 优雅关闭所有活跃窗口表面
    virtual void shutdown() = 0;

protected:
    IShellController() = default;
};

} // namespace dailycard::presentation
```

---

## 3. `JsonIpcRouter` 协议校验与路由规格

### 3.1 入参边界校验规范
遵循「在外部输入边界做明确校验」原则，`JsonIpcRouter` 对来自 WebView 的原始 JSON 字符串执行四步入口校验：
1. 调用无异常解析 `nlohmann::json::parse(rawJson, nullptr, false)`；语法损坏立即返回标准错误信封 `{"id": "", "ok": false, "error": {"code": "InvalidArgument", "message": "Malformed JSON"}}`。
2. 校验顶层必须为 Object，且包含字符串 `id`、非空字符串 `method` 以及对象类型的 `params`。
3. 按具体 `method` 校验必填参数类型（如 `card.markKnown` 必须包含非空字符串 `params.cardId`；`shell.movePillBy` 必须包含整数 `dx` 与 `dy`）。
4. 将 L3 返回的 `Result<T>` 统一映射为：
   - 成功：`{"id": reqId, "ok": true, "data": <serializedDto>, "error": null}`
   - 失败：`{"id": reqId, "ok": false, "error": {"code": "<ErrorCodeName>", "message": err.message}}`

### 3.2 全量 RPC 方法路由与线程分流字典

与前端 `web-ui/src/contracts/ipc.ts` 严格 1:1 映射：

| 前端 RPC `method` | 入参校验项 | 目标调用链 | 线程模型 |
| :--- | :--- | :--- | :--- |
| `shell.getSnapshot` | 无 | `IDailyCardService::getSnapshot()` | 主线程同步快返 |
| `shell.toggleCard` | 无 | `IDailyCardService::toggleCardVisible()` | 主线程同步快返 |
| `shell.hideCard` | 无 | `IDailyCardService::setCardVisible(false)` | 主线程同步快返 |
| `shell.minimizeToTray` | 无 | `IDailyCardService::setMinimizedToTray(true)` | 主线程同步快返 |
| `shell.restoreFromTray` | 可选 `bool openCard` | `IDailyCardService::setMinimizedToTray(false, openCard)`| 主线程同步快返 |
| `shell.movePillBy` | 必填 `int dx, dy` | `IShellController::movePillBy(dx, dy)` | 主线程直改窗口坐标 |
| `shell.openSettings` | 可选 `tab` 枚举字符串 | `IShellController::openSettingsSurface(tab)` | 主线程懒加载窗口 |
| `card.markKnown` | 必填非空 `cardId` | `IDailyCardService::markCardKnown(cardId)` | 主线程 SQLite 微事务 |
| `card.nextWithCheckIn` | 必填非空 `cardId` | `IDailyCardService::nextCardWithCheckIn(cardId)` | 主线程 SQLite 微事务 |
| `card.checkInAndClose` | 必填非空 `cardId` | `IDailyCardService::checkInAndCloseCard(cardId)` | 主线程 SQLite 微事务 |
| `buffer.triggerReplenish`| 无 | `IDailyCardService::triggerReplenish()` | 内部异步投递线程池 |
| `settings.get` | 无 | `ISettingsService::getSettings()` | 主线程同步快返 |
| `settings.save` | 校验 `AppSettingsDto` 字段类型 | `ISettingsService::saveSettings(dto)` | 主线程同步快返 |
| `settings.testConnection`| 必填 `baseUrl, apiKey, model` | `ITaskScheduler::postBackground` → `testConnection` | **后台线程执行，异步回调 `reply`** |
| `prompt.get` | 无 | `IPromptService::getPrompt()` | 主线程读小文件 |
| `prompt.save` | 必填字符串 `content` | `IPromptService::savePrompt(content)` | 主线程写小文件 |
| `prompt.resetDefault` | 无 | `IPromptService::resetDefaultPrompt()` | 主线程删除覆盖文件 |
| `history.list` | 可选 `query, domain, reason` | `IHistoryService::listHistory(filter)` | 主线程索引查询 |
| `history.restoreCard` | 必填非空 `cardId` | `IHistoryService::restoreCard(cardId)` | 主线程 SQLite 微事务 |

---

## 4. `ShellCoordinator` 多表面编排与几何定位设计

### 4.1 三窗口表面生命周期策略

| 窗口表面 | 视口尺寸（含透明投影边距） | 加载路由 | 生命周期策略 |
| :--- | :--- | :--- | :--- |
| **`pillSurface_`** | `168 × 52 px` | `#/pill` | `start()` 时创建并根据 `minimizedToTray` 显示，常驻桌面右上角（`acceptFocus = false` 不抢焦点） |
| **`cardSurface_`** | `456 × 336 px` | `#/card` | `start()` 时创建但初始隐藏（预热 DOM 消除首次点开白屏闪烁），按 `snapshot.cardVisible` 0ms 瞬时显隐 |
| **`settingsSurface_`**| `760 × 540 px` | `#/settings?tab=...` | **按需懒加载**：默认 `nullptr`（零内存占用）；用户打开设置时创建，点击窗口关闭按钮时销毁释放 WebView |

<a id="review-async-reply-lifetime"></a>

> **评审意见（P1，待处理）｜设置窗口关闭后的异步回复**
>
> 连通性测试在后台执行，关闭设置窗口会销毁 WebView。PAL 保证回复切回主线程，但尚未规定原 WebView 销毁或重新创建后如何处理迟到的回复。请规定关闭窗口时取消该窗口的请求，并由宿主在投递前检查原窗口实例仍然有效。[Linux PAL](./linux_platform_design.md)

### 4.2 屏幕工作区自适应定位与边缘防裁剪算法
设当前显示器可用工作区（扣除系统顶栏与 Dock）为 `W = {wx, wy, ww, wh}`：

1. **胶囊位置计算（右/顶相对偏移锚定）**：
   ```text
   pillX = clamp(W.right() - 168 - pillOffset.right, W.x + 4, W.right() - 168 - 4)
   pillY = clamp(W.y + pillOffset.top,               W.y + 4, W.bottom() - 52 - 4)
   ```
   *(以右边缘偏移量存储而非绝对 `x` 坐标，可保证外接不同分辨率显示器时胶囊始终自然贴靠右上角。)*

2. **卡片弹窗跟随与上下翻转算法**：
   - 水平方向默认与胶囊右边缘对齐，并限制不超出屏幕左右安全边（`8px`）：
     `cardX = clamp(pillX + 168 - 456, W.x + 8, W.right() - 456 - 8)`
   - 垂直方向默认置于胶囊正下方 `4px` 处：
     `cardY = pillY + 52 + 4`
   - 若胶囊被拖拽至屏幕下半部导致 `cardY + 336 > W.bottom() - 8`，自动翻折至胶囊正上方：
     `cardY = max(W.y + 8, pillY - 336 - 4)`

3. **拖拽移动与防抖持久化**：
   - `movePillBy(dx, dy)` 立即调用 `pillSurface_->moveBy(dx, dy)`（若 `cardSurface_->isVisible()` 则同步重算并移动 `cardSurface_`），实现零卡顿跟手；
   - 反推更新内存中的 `pillOffset = {W.right() - pillBounds.right(), pillBounds.y - W.y}`，在停止拖拽 `500ms` 后异步调用 `ISettingsService::savePillOffset` 落库，避免鼠标移动每帧刷写 SQLite。

### 4.3 领域事件驱动的 UI 与系统托盘同步
`ShellCoordinator` 实现 `domain::IDomainEventListener`：
- 当后台线程触发 `onShellSnapshotUpdated(snap)` 或 `onDailyCycleRollover(snap)` 时，统一通过 `IMainThreadDispatcher::postToMain` 切回 GUI 主线程执行：
  1. **多窗口可见性收敛**：对齐 `pillSurface_`（依据 `!snap.minimizedToTray`）与 `cardSurface_`（依据 `!snap.minimizedToTray && snap.cardVisible`）的显隐状态；若为 `onDailyCycleRollover` 事件，自动恢复右上角胶囊显示；
  2. **跨表面事件广播**：序列化 `{"event": "shell.stateUpdated", "payload": snapDto}`，向当前所有已创建的窗口表面调用 `webView().pushServerEvent(...)`；
  3. **系统托盘同步**：
     - 图标切换：`snap.checkedInToday ? TrayIconState::CheckedIn : TrayIconState::Unchecked`；
     - 菜单刷新：实时更新 `toggle_pill` 文案与 `足迹与缓冲槽（待推 N 张）` 动态计数。

<a id="review-snapshot-order"></a>

> **评审意见（P1，待处理）｜后台快照与 RPC 响应的应用顺序**
>
> 后台巡检和补货快照经主线程队列投递，打卡或关窗 RPC 同时可以返回更新的快照。前端 `AppStore` 会直接应用两类快照。若旧快照迟到，刚收起的卡片可能重新打开，胶囊也可能恢复旧状态。请定义状态变更的串行化规则，让宿主和前端依照同一顺序应用快照，例如使用单调递增的状态版本丢弃过期值。[前端 AppStore](../../web-ui/src/store/appStore.ts)

---

## 5. CMake 模块边界与单元测试要点

- **CMake 目标**：`dc_presentation`（`STATIC` 库）
  - `PUBLIC` 依赖：`dc_contracts`
  - `PRIVATE` 依赖：`nlohmann_json::nlohmann_json`
- **单元测试覆盖**（注入 `MockDailyCardService`、`MockWindowManager`、`MockSystemTray`、`MockScreenMetrics`）：
  - 测试 `JsonIpcRouter` 对畸形 JSON、未知 `method`、缺失 `cardId` 的边界错误返回，以及全部 19 个合法方法的序列化准确性；
  - 测试 `ShellCoordinator` 在 `1920×1080` 与 `2560×1440` 工作区四角边界下的胶囊/卡片防裁剪与底部向上翻转坐标计算；
  - 测试打卡完成自动隐藏 `CardSurface`、切换托盘图标，以及 `13:30` 周期翻转时从托盘自动唤醒胶囊窗的编排逻辑。
