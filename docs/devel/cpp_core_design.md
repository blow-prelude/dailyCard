# DailyCard C++ 平台无关核心层详细设计方案

## 一、文档范围与分层定位

本文档定义 **DailyCard** 中所有**与操作系统完全解耦的 C++17 核心模块**，涵盖整体七层架构中的 **公共基础层（Common）**、**L2 表现桥接与窗口编排层**、**L3 核心业务领域层**、**L4 数据持久层**、**L5 外部知识与模型网关层** 以及 **L6 跨平台通用设施（HTTP / 日志 / 调度器）**。

- **跨平台不变性承诺**：本文档涉及的全部头文件与源码（`include/dailycard/{common,domain,ports,presentation}/` 与 `src/{domain,presentation,persistence,gateway,infra}/`）严禁包含任何平台原生头文件（如 `<gtk/gtk.h>`、`<X11/Xlib.h>`、`<windows.h>`）及平台条件编译宏，在 Linux 与后续 Windows 移植中保持 **100% 源码级直接复用**。
- **与系统适配层的边界**：涉及桌面窗口、WebView 容器、系统托盘、屏幕工作区、系统标准目录与单实例锁的抽象契约（PAL）及 Linux 原生实现，详见姊妹文档《[linux_platform_design.md](./linux_platform_design.md)》。

```mermaid
flowchart TD
    L1["L1 前端视图层 (web-ui, 已实现)"]
    subgraph CppCore["C++ 平台无关核心层 (本文档范围)"]
        L2_Router["L2: IpcRouter (JSON-RPC 协议编解码与线程分流)"]
        L2_Coord["L2: ShellCoordinator (三表面窗口编排与托盘状态联动)"]
        L3_Facade["L3: Application Services (IShellService / ICardService / ISettingsService)"]
        L3_Pipe["L3: CuratorPipeline (Agentic 检索 -> 提取 -> 合成 -> 200字硬校验)"]
        L3_Cycle["L3: CyclePolicy (13:30 逻辑周期状态机)"]
        Ports["L3 领域端口纯虚契约 (Ports)"]
        L4["L4: SQLite 仓储群 + SeedLoader + PromptStore"]
        L5["L5: AnthropicLlmClient + CompositeSearch + LexborExtractor"]
        L6_Infra["L6 通用设施: CprHttpClient + SpdlogLogger + CronScheduler"]
    end
    PAL["L6/L7: PAL 桌面宿主契约与 Linux 原生驱动 (见 linux_platform_design.md)"]

    L1 <-- "JSON-RPC / Events" --> L2_Router
    L2_Router --> L3_Facade
    L2_Router --> L2_Coord
    L2_Coord --> L3_Facade
    L2_Coord --> PAL
    L3_Facade --> L3_Cycle
    L3_Facade --> L3_Pipe
    L3_Facade --> Ports
    L3_Pipe --> Ports
    L4 -. "实现仓储端口" .-> Ports
    L5 -. "实现外部网关端口" .-> Ports
    L4 --> PAL
    L5 --> L6_Infra
```

---

## 二、公共基础契约设计（`include/dailycard/common/`）

所有跨模块调用统一遵守**无异常穿透、显式错误传递、协作式可取消**三项基础准则。

### 1. 统一错误模型与 `Result<T>`（`common/result.hpp`）
底层采用高星单头文件库 `tl::expected<T, Error>`，禁止 `SQLite::Exception`、`nlohmann::json::exception` 等三方异常跨出各自实现层。

```cpp
#pragma once
#include <string>
#include <tl/expected.hpp>

namespace dailycard {

enum class ErrorCode {
    Ok = 0,
    InvalidArgument,       // 入参非法（如时间格式非 HH:mm、URL 非法）
    NotFound,              // 指定卡片 ID 或配置键不存在
    StorageIoError,        // SQLite 读写失败、文件权限异常或磁盘满
    SchemaMigrationFailed, // 数据库版本迁移失败
    NetworkUnreachable,    // DNS 解析失败、连接超时或断网
    HttpStatusError,       // 非 2xx HTTP 响应
    LlmAuthFailed,         // Anthropic 401/403 API Key 无效或额度耗尽
    LlmRateLimited,        // Anthropic 429 触发限流
    LlmInvalidFormat,      // 模型输出不符合预期 JSON Schema 或违背 3x3 结构
    ContentValidationFailed, // 单卡超过 200 字硬上限或与历史指纹重复
    SearchEmptyResult,     // 搜索引擎未返回有效技术文档结果
    ExtractionFailed,      // 目标网页无有效正文或反爬拦截
    Cancelled,             // 应用退出或超时触发 CancelToken 中断
    PlatformError          // 底层窗口/WebView/托盘系统调用失败
};

struct Error {
    ErrorCode code{ErrorCode::Ok};
    std::string component; // 产生错误的模块名，如 "AnthropicLlmClient"
    std::string message;   // 面向日志与前端提示的可读诊断文本
    int rawStatus{0};      // 可选原始状态码（如 HTTP 429 或 SQLite 错误码）
};

template <typename T>
using Result = tl::expected<T, Error>;

using VoidResult = tl::expected<void, Error>;

} // namespace dailycard
```

### 2. 协作式取消令牌与抽象时钟（`common/cancel_token.hpp` & `common/i_clock.hpp`）
```cpp
#pragma once
#include <atomic>
#include <chrono>
#include <memory>

namespace dailycard {

class CancelToken {
public:
    CancelToken() : cancelled_(std::make_shared<std::atomic<bool>>(false)) {}
    explicit CancelToken(std::shared_ptr<std::atomic<bool>> state)
        : cancelled_(std::move(state)) {}

    bool isCancelled() const noexcept {
        return cancelled_ && cancelled_->load(std::memory_order_acquire);
    }

private:
    std::shared_ptr<std::atomic<bool>> cancelled_;
};

class CancelSource {
public:
    CancelSource() : state_(std::make_shared<std::atomic<bool>>(false)) {}
    CancelToken token() const noexcept { return CancelToken{state_}; }
    void cancel() noexcept { state_->store(true, std::memory_order_release); }

private:
    std::shared_ptr<std::atomic<bool>> state_;
};

// 抽象挂钟接口：生产环境读取系统本地时间，单元测试可注入 FakeClock 测试 13:30 跨日边界
class IClock {
public:
    virtual ~IClock() = default;
    virtual std::chrono::system_clock::time_point now() const = 0;
    // 返回本地时区分解后的年月日时分（避免跨平台 localtime_r / localtime_s 宏污染业务层）
    struct LocalDateTime {
        int year{2026};
        int month{1};   // 1..12
        int day{1};     // 1..31
        int hour{0};    // 0..23
        int minute{0};  // 0..59
        int second{0};  // 0..59
    };
    virtual LocalDateTime localNow() const = 0;
};

} // namespace dailycard
```

### 3. 日志与后台任务调度契约（`common/i_logger.hpp` & `common/i_task_scheduler.hpp`）
```cpp
#pragma once
#include <chrono>
#include <functional>
#include <string_view>

namespace dailycard {

enum class LogLevel { Trace, Debug, Info, Warn, Error };

class ILogger {
public:
    virtual ~ILogger() = default;
    virtual void log(LogLevel level, std::string_view module, std::string_view message) = 0;
};

class ITaskScheduler {
public:
    virtual ~ITaskScheduler() = default;
    // 投递异步任务至后台工作线程池
    virtual void postBackground(std::function<void()> task) = 0;
    // 注册周期性巡检任务（如每 15 秒检查一次挂钟是否跨过每日 13:30）
    virtual std::uint64_t schedulePeriodic(std::chrono::milliseconds interval,
                                           std::function<void()> task) = 0;
    virtual void cancelPeriodic(std::uint64_t timerId) = 0;
    virtual void shutdown() = 0;
};

} // namespace dailycard
```

---

## 三、L3 核心业务领域层详细设计（`domain/` & `ports/`）

### 1. 领域实体与值对象定义（`include/dailycard/domain/entities.hpp`）
字段语义与前端 `web-ui/src/contracts/ipc.ts` 严格对齐：

```cpp
#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace dailycard::domain {

enum class PillVisualState { Unchecked, CheckedIn, Unconfigured, SyncError };
enum class ThemeMode { Light, Dark, System };
enum class ConsumeReason { CheckedIn, MarkedKnown };
enum class SettingsTab { Config, Prompt, Footprint };

struct Card {
    std::string id;          // 全局唯一 ID (UUID 或确定性种子 ID)
    std::string groupId;     // 所属 3 连递进组 ID
    std::string domain;      // 领域标签，如 "C++ · 异常安全与移动"
    int stepIndex{1};        // 组内递进阶数: 1 | 2 | 3
    int stepTotal{3};        // 固定为 3
    std::string title;       // 追问式标题 (≤ 30 字)
    std::string body;        // 精炼正文 (纯文本去标记后严格 ≤ 200 字，含 `code` 与 **bold**)
    std::size_t charCount{0};// 去除反引号与双星号后的真实可见字符数 (UTF-8 码点数)
    std::string topicKey;    // 归一化核心机制指纹，用于快速语义去重，如 "cpp.vector.move_if_noexcept"
    std::string sourceUrl;   // 可选权威出处 URL
};

struct CardGroup {
    std::string groupId;
    std::string domain;
    std::vector<Card> cards; // 严格按 stepIndex 1 -> 2 -> 3 排序的 3 张卡片
};

struct TopicFingerprint {
    std::string domain;
    std::string topicKey;
    std::string title;
};

struct LlmConfig {
    std::string baseUrl{"https://api.anthropic.com"};
    std::string apiKey;
    std::string model{"claude-sonnet-4-6"};

    bool isConfigured() const noexcept { return !apiKey.empty() && !baseUrl.empty(); }
};

struct SearchConfig {
    std::string searxngBaseUrl; // 可选，留空则默认走 DuckDuckGo HTML + 权威域名加权
};

struct WindowPosition {
    int offsetRight{24}; // 距屏幕工作区右边缘像素偏移（跨分辨率自适应更稳健）
    int offsetTop{48};   // 距屏幕工作区上边缘像素偏移
};

struct AppSettings {
    LlmConfig llm;
    SearchConfig search;
    std::string dailyResetTime{"13:30"}; // "HH:mm"
    ThemeMode theme{ThemeMode::Light};
    WindowPosition pillPosition{};
};

struct ShellSnapshot {
    std::string cycleId;                 // 如 "2026-11-25_1330"
    bool checkedInToday{false};
    PillVisualState pillState{PillVisualState::Unchecked};
    bool minimizedToTray{false};
    bool cardVisible{false};
    std::optional<Card> currentCard;     // 缓冲槽队首卡片（若槽空则为 nullopt）
    std::size_t bufferedCount{0};        // 待推送槽余量 (恒定目标 ≥ 9)
    std::size_t learnedTotalCount{0};    // 历史已打卡 + 已掌握总数
    int streakDays{0};                   // 累计完成打卡的逻辑周期数
    bool isReplenishing{false};          // 后台是否正在执行 3x3 抓取管线
    std::optional<std::string> lastSyncError;
    ThemeMode theme{ThemeMode::Light};
    std::string dailyResetTime{"13:30"};
};

struct HistoryItem {
    Card card;
    ConsumeReason reason{ConsumeReason::CheckedIn};
    std::string consumedAtIso; // ISO-8601 时间戳
    std::string cycleId;
};

struct HistoryQuery {
    std::string keyword;
    std::string domainFilter{"all"}; // "all" | "c++" | "linux"
    std::optional<ConsumeReason> reasonFilter;
    std::size_t limit{200};
};

struct PromptDocument {
    std::string content;
    bool isCustom{false};
};

struct SearchTopicPlan {
    std::string domain;             // 如 "Linux · 虚拟内存与页表"
    std::string subTopicFocus;      // 本组聚焦的二面/三面盲区描述
    std::vector<std::string> queries; // 1~2 条高信噪比中英文搜索词
};

struct ConnectionTestReport {
    bool ok{false};
    int latencyMs{0};
    std::string message;
};

} // namespace dailycard::domain
```

---

### 2. 对上暴露的领域应用服务接口（Inbound Ports — `include/dailycard/domain/services.hpp`）
遵循**接口隔离原则（ISP）**，按职责拆分为四个正交应用服务接口供 L2 调用，并通过 `IDomainEventSink` 向 L2 推送异步领域状态变更：

```cpp
#pragma once
#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <functional>
#include <memory>

namespace dailycard::domain {

// 领域事件订阅回调（由 L2 ShellCoordinator 实现并注册）
class IDomainEventListener {
public:
    virtual ~IDomainEventListener() = default;
    // 任意引起 ShellSnapshot 变化的业务动作或后台补货完成时触发
    virtual void onShellSnapshotChanged(const ShellSnapshot& snapshot) = 0;
    // 跨过每日 13:30 重置时间点进入新打卡周期时专门触发（唤醒悬浮窗）
    virtual void onDailyCycleRollover(const ShellSnapshot& snapshot) = 0;
};

// 1. 核心壳层状态与卡片流转服务
class IDailyCardService {
public:
    virtual ~IDailyCardService() = default;

    // 启动初始化：检查数据库、冷启动导入 9 张种子卡、对齐当前 13:30 周期、检查低水位补货
    virtual VoidResult initialize() = 0;

    virtual Result<ShellSnapshot> getSnapshot() const = 0;
    virtual Result<ShellSnapshot> setCardVisible(bool visible) = 0;
    virtual Result<ShellSnapshot> toggleCardVisible() = 0;
    virtual Result<ShellSnapshot> setMinimizedToTray(bool minimized,
                                                     std::optional<bool> openCard = std::nullopt) = 0;

    // 三枚卡片核心按钮动作
    virtual Result<ShellSnapshot> markCardKnown(const std::string& cardId) = 0;
    virtual Result<ShellSnapshot> nextCardWithCheckIn(const std::string& cardId) = 0;
    virtual Result<ShellSnapshot> checkInAndCloseCard(const std::string& cardId) = 0;

    // 手动请求后台立即触发一次 3x3 补货管线
    virtual Result<ShellSnapshot> triggerManualReplenish() = 0;

    virtual void addEventListener(std::shared_ptr<IDomainEventListener> listener) = 0;
};

// 2. 配置与连通性应用服务
class ISettingsService {
public:
    virtual ~ISettingsService() = default;
    virtual Result<AppSettings> getSettings() const = 0;
    virtual Result<AppSettings> saveSettings(const AppSettings& settings) = 0;
    virtual VoidResult savePillPosition(const WindowPosition& pos) = 0;
    virtual Result<ConnectionTestReport> testLlmConnection(const LlmConfig& candidateCfg,
                                                           const CancelToken& token) = 0;
};

// 3. 抓取 Prompt 模板应用服务
class IPromptService {
public:
    virtual ~IPromptService() = default;
    virtual Result<PromptDocument> getPrompt() const = 0;
    virtual Result<PromptDocument> saveCustomPrompt(const std::string& content) = 0;
    virtual Result<PromptDocument> resetToDefaultPrompt() = 0;
};

// 4. 历史足迹查询与误触恢复服务
class IHistoryService {
public:
    virtual ~IHistoryService() = default;
    virtual Result<std::vector<HistoryItem>> queryHistory(const HistoryQuery& query) const = 0;
    // 将误触“已学过”的卡片从历史移回缓冲槽队首
    virtual Result<ShellSnapshot> restoreCardToFront(const std::string& cardId) = 0;
};

} // namespace dailycard::domain
```

---

### 3. 对下要求的领域端口纯虚契约（Outbound Ports — `include/dailycard/ports/`）
L3 仅通过下列纯虚端口与数据库、文件系统、HTTP、搜索引擎及大模型交互：

```cpp
// include/dailycard/ports/repositories.hpp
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
    virtual Result<std::optional<domain::Card>> peekFrontCard() = 0;
    virtual VoidResult consumeCard(const std::string& cardId,
                                   domain::ConsumeReason reason,
                                   const std::string& cycleId,
                                   const std::string& consumedAtIso) = 0;
    virtual VoidResult restoreCardToFront(const std::string& cardId) = 0;
    virtual Result<std::size_t> countBufferedCards() = 0;
    virtual Result<std::size_t> countHistoryCards() = 0;
    virtual VoidResult appendCardGroups(const std::vector<domain::CardGroup>& groups) = 0;
    virtual Result<std::vector<domain::HistoryItem>> queryHistory(
        const domain::HistoryQuery& query) = 0;
    virtual Result<std::vector<domain::TopicFingerprint>> listAllTopicFingerprints() = 0;
};

class ICheckInRepository {
public:
    virtual ~ICheckInRepository() = default;
    virtual Result<bool> isCycleCheckedIn(const std::string& cycleId) = 0;
    virtual VoidResult recordCycleCheckIn(const std::string& cycleId,
                                          const std::string& checkedAtIso) = 0;
    virtual Result<int> countTotalCheckedCycles() = 0;
    virtual Result<std::optional<std::string>> getLastActiveCycleId() = 0;
    virtual VoidResult setLastActiveCycleId(const std::string& cycleId) = 0;
};

class IConfigRepository {
public:
    virtual ~IConfigRepository() = default;
    virtual Result<domain::AppSettings> loadSettings() = 0;
    virtual VoidResult saveSettings(const domain::AppSettings& settings) = 0;
};

class IPromptStore {
public:
    virtual ~IPromptStore() = default;
    virtual Result<domain::PromptDocument> loadActivePrompt() = 0;
    virtual Result<domain::PromptDocument> saveCustomPrompt(const std::string& content) = 0;
    virtual Result<domain::PromptDocument> resetCustomPrompt() = 0;
};

class ISeedCardLoader {
public:
    virtual ~ISeedCardLoader() = default;
    virtual Result<std::vector<domain::CardGroup>> loadBuiltInSeeds() = 0;
};

} // namespace dailycard::ports
```

```cpp
// include/dailycard/ports/gateways.hpp
#pragma once
#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace dailycard::ports {

struct HttpRequest {
    std::string method{"GET"};
    std::string url;
    std::map<std::string, std::string> headers;
    std::string body;
    int connectTimeoutMs{8000};
    int totalTimeoutMs{45000};
};

struct HttpResponse {
    int statusCode{0};
    std::map<std::string, std::string> headers;
    std::string body;
    int elapsedMs{0};
};

// 跨平台 HTTP/TLS 传输契约（由 L6 CprHttpClient 实现）
class IHttpClient {
public:
    virtual ~IHttpClient() = default;
    virtual Result<HttpResponse> send(const HttpRequest& req, const CancelToken& token) = 0;
};

struct SearchHit {
    std::string title;
    std::string url;
    std::string snippet;
    int authorityScore{0};
};

struct ExtractedDocument {
    std::string url;
    std::string title;
    std::string cleanContent;
};

class IWebSearchEngine {
public:
    virtual ~IWebSearchEngine() = default;
    virtual Result<std::vector<SearchHit>> search(const std::string& query,
                                                  const domain::SearchConfig& cfg,
                                                  std::size_t maxResults,
                                                  const CancelToken& token) = 0;
};

class IContentExtractor {
public:
    virtual ~IContentExtractor() = default;
    virtual Result<ExtractedDocument> fetchAndExtract(const std::string& url,
                                                      std::size_t maxChars,
                                                      const CancelToken& token) = 0;
};

class ILlmClient {
public:
    virtual ~ILlmClient() = default;
    virtual Result<domain::ConnectionTestReport> testConnection(
        const domain::LlmConfig& cfg, const CancelToken& token) = 0;

    virtual Result<std::vector<domain::SearchTopicPlan>> planSearchTopics(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<domain::TopicFingerprint>& excludedTopics,
        const CancelToken& token) = 0;

    virtual Result<std::vector<domain::CardGroup>> synthesizeCardGroups(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<ExtractedDocument>& references,
        const std::vector<domain::TopicFingerprint>& excludedTopics,
        const CancelToken& token) = 0;
};

} // namespace dailycard::ports
```

---

### 4. 核心领域算法与管线细节

#### （1）`CyclePolicy`：每日 `13:30` 逻辑打卡周期判定
- 设配置重置时间为 `(resetH, resetM)`（默认 `13:30`），当前本地时间为 `T = (Y, M, D, h, m)`：
  - 若 `h * 60 + m < resetH * 60 + resetM`，则当前时刻仍归属于**前一日周期**，取日期 `D_anchor = (Y, M, D) - 1 day`；
  - 否则归属于**当日周期**，取 `D_anchor = (Y, M, D)`；
  - 生成确定性周期标识：`CycleId = format("{:04d}-{:02d}-{:02d}_{:02d}{:02d}", D_anchor, resetH, resetM)`。
- **跨周期唤醒巡检**：`ITaskScheduler` 每 `15s` 调用一次 `DailyCardService::checkCycleRollover()`。一旦当前计算的 `CycleId != lastActiveCycleId_`（包含电脑合盖睡眠跨越 `13:30` 后唤醒的场景）：
  1. 更新 `lastActiveCycleId_` 并持久化至 `ICheckInRepository`；
  2. 将内存态 `checkedInToday = false`、`minimizedToTray = false`；
  3. 触发 `onDailyCycleRollover(snapshot)`，通知 L2 将右上角悬浮窗恢复显示并切回亮态。

#### （2）`CuratorPipeline`：双水位缓冲槽与五阶段 Agentic 检索抓取管线
- **触发条件与防重入保护**：
  - 维护 `std::atomic<bool> replenishing_{false}`；
  - 当 `countBufferedCards() < 9` 且 `LlmConfig::isConfigured() == true`（或用户手动点击“立即补充一批”）时，若 `!replenishing_.exchange(true)`，向 `ITaskScheduler::postBackground` 投递补货作业。
- **五阶段管线执行细节**：
  1. **读取约束**：调用 `IPromptStore::loadActivePrompt()` 获取基础 Prompt；调用 `ICardRepository::listAllTopicFingerprints()` 提取全量历史已学 + 槽内待推主题指纹（仅传 `domain + topicKey + title` 紧凑摘要，单条约 `~40 tokens`，即便累计 500 张卡也仅占 `~20k tokens`）。
  2. **规划检索词（LLM Step 1）**：调用 `ILlmClient::planSearchTopics` 生成 3 个互不重叠的子域（C++ 与 Linux 混配，如 2 组 C++ + 1 组 Linux 或 1 组 C++ + 2 组 Linux）及每个子域 2 条精准英文/中文技术检索式。
  3. **检索与网页正文提取（Web Step 2）**：对 3 个子域依次调用 `IWebSearchEngine::search` 获取前 4 条高分结果，按 `authorityScore` 降序尝试 `IContentExtractor::fetchAndExtract`（每组成功提取 2 篇高信噪比技术原文即止，单篇裁剪上限 `2400` 字符）。
  4. **3×3 递进合成与硬校验（LLM Step 3 + `CardBatchValidator`）**：
     - 调用 `ILlmClient::synthesizeCardGroups` 生成 3 组 × 3 张卡片；
     - **`CardBatchValidator` 逐卡校验**：
       - 结构完整性：必须为 3 组，每组严格包含 `stepIndex = 1, 2, 3`；
       - **字数硬红线**：剥离行内反引号 `` ` `` 与加粗 `**` 后，按 UTF-8 码点统计可见字数，**必须满足 `50 <= charCount <= 200`**（若某张卡在 `201~240` 字之间，允许携带该卡发起一次轻量压缩修正调用；仍不达标则整组拒绝入库）；
       - 去重硬校验：新卡片的归一化 `topicKey` 及标题编辑距离不得与 `excludedTopics` 撞车。
  5. **事务入槽与广播**：校验通过后调用 `ICardRepository::appendCardGroups` 一次性追加 9 张卡至队尾，清除 `replenishing_ = false` 与 `lastSyncError`，广播最新 `ShellSnapshot`。

---

## 四、L4 数据持久层详细设计（`src/persistence/`）

数据库文件统一存放于 `IPlatformPaths::dataDir() / "dailycard.db"`，连接初始化时开启 `PRAGMA journal_mode = WAL;` 与 `PRAGMA foreign_keys = ON;`。

### SQLite 表结构设计（Schema v1）

```sql
-- 1. Schema 版本表
CREATE TABLE IF NOT EXISTS schema_migrations (
    version     INTEGER PRIMARY KEY,
    applied_at  TEXT NOT NULL
);

-- 2. 卡片组元数据表
CREATE TABLE IF NOT EXISTS card_groups (
    group_id    TEXT PRIMARY KEY,
    domain      TEXT NOT NULL,
    created_at  TEXT NOT NULL
);

-- 3. 卡片主表（同时承载待推送缓冲队列与历史已消费卡片，零数据搬移开销）
CREATE TABLE IF NOT EXISTS cards (
    id              TEXT PRIMARY KEY,
    group_id        TEXT NOT NULL REFERENCES card_groups(group_id),
    domain          TEXT NOT NULL,
    step_index      INTEGER NOT NULL CHECK(step_index BETWEEN 1 AND 3),
    step_total      INTEGER NOT NULL DEFAULT 3,
    title           TEXT NOT NULL,
    body            TEXT NOT NULL,
    char_count      INTEGER NOT NULL CHECK(char_count <= 200),
    topic_key       TEXT NOT NULL,
    source_url      TEXT NOT NULL DEFAULT '',
    -- status: 'buffered' (待推送槽) | 'checked_in' (打卡已学) | 'marked_known' (标记已学过)
    status          TEXT NOT NULL DEFAULT 'buffered',
    queue_order     INTEGER NOT NULL, -- 队首出列排序键；误触恢复时赋 min(queue_order) - 1
    consumed_at     TEXT,
    consumed_cycle  TEXT
);

CREATE INDEX IF NOT EXISTS idx_cards_buffer_queue
    ON cards(status, queue_order ASC) WHERE status = 'buffered';
CREATE INDEX IF NOT EXISTS idx_cards_history_time
    ON cards(consumed_at DESC) WHERE status != 'buffered';
CREATE INDEX IF NOT EXISTS idx_cards_topic_key
    ON cards(topic_key);

-- 4. 逻辑打卡周期记录表（以 "YYYY-MM-DD_HHmm" 为主键）
CREATE TABLE IF NOT EXISTS checkin_cycles (
    cycle_id        TEXT PRIMARY KEY,
    checked_in_at   TEXT NOT NULL
);

-- 5. 键值配置表（API 配置、重置时间、主题、窗口位置、上次活跃周期 ID）
CREATE TABLE IF NOT EXISTS app_kv_settings (
    key             TEXT PRIMARY KEY,
    value           TEXT NOT NULL,
    updated_at      TEXT NOT NULL
);
```

- **单表状态流转优势**：`cards` 表通过 `status` 与部分索引（Partial Index）同时支撑缓冲队列与历史去重库——消费卡片时仅需单条原子 `UPDATE cards SET status=?, consumed_at=?, consumed_cycle=? WHERE id=?`；误触恢复时仅需 `UPDATE cards SET status='buffered', queue_order=(SELECT COALESCE(MIN(queue_order),0)-1 FROM cards WHERE status='buffered'), consumed_at=NULL WHERE id=?`，O(1) 毫秒级完成且天然保留全量去重指纹。
- **Prompt 文件存储（`FilePromptTemplateStore`）**：
  - 默认模板路径：`IPlatformPaths::resourceDir() / "prompts/default_curator.md"`；
  - 用户微调覆盖路径：`IPlatformPaths::configDir() / "custom_curator.md"`（重置默认时直接删除该覆盖文件即可）。

---

## 五、L5 外部知识与模型网关层详细设计（`src/gateway/`）

### 1. `AnthropicLlmClient`（仅适配 Anthropic Messages 协议）
- **Endpoint 规范化规则**：
  - 若用户输入的 `baseUrl` 已以 `/v1/messages` 结尾则原样使用；
  - 若以 `/v1` 结尾则拼接 `/messages`；
  - 否则去除末尾 `/` 后拼接 `/v1/messages`（兼容官方 `https://api.anthropic.com` 与各类第三方 Anthropic 转发网关）。
- **标准请求头**：
  - `x-api-key: <apiKey>`
  - `anthropic-version: 2023-06-01`
  - `content-type: application/json`
- **结构化输出保证**：利用 Anthropic 原生 **Tool Use 强制 Schema 模式**（定义工具 `emit_search_plan` 与 `emit_curated_card_groups` 并设置 `"tool_choice": {"type": "tool", "name": "..."}`），迫使模型 100% 输出严格符合字段类型约束的 JSON 对象，彻底规避自由文本 Markdown 代码块解析失败问题。

### 2. `CompositeWebSearchEngine`（免 Key 检索 + 权威加权 + SearXNG 互备）
- **通道选择**：若 `SearchConfig::searxngBaseUrl` 非空，优先请求 `<searxngBaseUrl>/search?q=<encoded>&format=json&categories=it`；若留空或请求失败，自动走 `DuckDuckGoHtmlSearchProvider`（请求 `https://html.duckduckgo.com/html/?q=<encoded>` 并用 `lexbor` 选择器 `.result__a` / `.result__snippet` 提取真实外链）。
- **权威技术源加权矩阵**：
  - 一级权威源（`+35 分`）：`en.cppreference.com`、`zh.cppreference.com`、`man7.org`、`docs.kernel.org`、`lwn.net`、`isocpp.org`
  - 二级优质源（`+20 分`）：`gcc.gnu.org`、`clang.llvm.org`、`github.com`（文档/Wiki/Issue 深度讨论）、`abseil.io`、`folly` 文档
  - 降权/过滤黑名单（直接剔除）：短视频平台、需登录可见论坛、纯广告聚合站。

### 3. `LexborContentExtractor`（基于 `lexbor` 的 HTML5 净化流水线）
封装 RAII 守卫 `LexborDocPtr` 自动调用 `lxb_html_document_destroy` 杜绝 C 结构体内存泄漏，分三步提取：
1. **剪枝去噪**：通过 `lexbor` CSS Selector 匹配 `script, style, noscript, svg, nav, footer, header, aside, form, iframe, .navbar, .sidebar, .toc, .ads` 并从 DOM 树移除。
2. **主容器聚焦**：按优先级依次探测 `article` → `main` → `#mw-content-text`（cppreference 主体）→ `.man-text` → `body`。
3. **语义文本序列化**：深度优先遍历主容器文本节点；遇到 `<code>`/`<tt>` 自动包裹反引号 `` `...` ``，遇到 `<pre>` 保留紧凑缩进摘要，合并多余空白符后截断至 `maxChars`。

---

## 六、L2 表现桥接与窗口编排层详细设计（`src/presentation/`）

### 1. `IpcRouter`：L1 ↔ L2 全方法路由映射表
`IpcRouter` 接收 `IWebViewHost::bindRpcHandler` 传入的 `reqJson` 与异步 `reply` 回调，解析 `{"id", "method", "params"}` 后按以下规则分发（严格对应前端 `web-ui/src/contracts/ipc.ts`）：

| 前端 RPC `method` | 路由目标服务方法 | 执行线程策略 | 附加窗口编排副作用 |
| :--- | :--- | :--- | :--- |
| `shell.getSnapshot` | `IDailyCardService::getSnapshot()` | 主线程直返 | 无 |
| `shell.toggleCard` | `IDailyCardService::toggleCardVisible()` | 主线程直返 | `ShellCoordinator` 显示/隐藏 `CardSurface` 并对齐胶囊坐标 |
| `shell.hideCard` | `IDailyCardService::setCardVisible(false)` | 主线程直返 | `ShellCoordinator` 隐藏 `CardSurface`（不消费卡片） |
| `shell.minimizeToTray`| `IDailyCardService::setMinimizedToTray(true)`| 主线程直返 | 隐藏 `PillSurface` 与 `CardSurface`，刷新托盘菜单 |
| `shell.restoreFromTray`| `IDailyCardService::setMinimizedToTray(false, openCard)`| 主线程直返 | 显示 `PillSurface`，按需展开 `CardSurface` |
| `shell.movePillBy` | `ShellCoordinator::movePillBy(dx, dy)` | 主线程直返 | 实时移动 `PillSurface`（及已展开的 `CardSurface`），防抖落盘新偏移坐标 |
| `shell.openSettings` | `ShellCoordinator::openSettingsWindow(tab)` | 主线程直返 | 懒加载创建或聚焦 `SettingsSurface`，广播 `settings.openTabRequested` |
| `card.markKnown` | `IDailyCardService::markCardKnown(cardId)` | 主线程快速事务 | 广播新快照（缓冲 `<9` 时内部自动派生后台补货） |
| `card.nextWithCheckIn` | `IDailyCardService::nextCardWithCheckIn(cardId)` | 主线程快速事务 | 广播新快照，`PillSurface` 立即变为 `45%` 变暗态，托盘图标变为已打卡态 |
| `card.checkInAndClose`| `IDailyCardService::checkInAndCloseCard(cardId)` | 主线程快速事务 | 自动隐藏 `CardSurface`，`PillSurface` 切换为变暗态 |
| `buffer.triggerReplenish`| `IDailyCardService::triggerManualReplenish()`| 投递后台线程池 | 立即返回 `isReplenishing=true` 快照，完成后事件推送 |
| `settings.get` / `save`| `ISettingsService::getSettings` / `saveSettings` | 主线程快速读写 | 保存后同步刷新主题、重置时刻与广播 `shell.stateUpdated` |
| `settings.testConnection`| `ISettingsService::testLlmConnection` | **投递后台线程池** | 后台网络探测完成后调用异步 `reply` 返回延迟，绝不阻塞 GUI |
| `prompt.get` / `save` / `resetDefault` | `IPromptService` 对应方法 | 主线程快速读写 | 无 |
| `history.list` | `IHistoryService::queryHistory` | 主线程只读查询 | 无 |
| `history.restoreCard` | `IHistoryService::restoreCardToFront(cardId)`| 主线程快速事务 | 广播最新 `ShellSnapshot`（队首立即变为刚恢复的卡片） |

### 2. `ShellCoordinator`：多表面窗口几何定位算法
设 `IScreenMetrics::getPrimaryWorkArea()` 返回桌面扣除系统顶栏与 Dock 后的可用矩形 `W = {wx, wy, ww, wh}`，各表面视口规格（含透明投影羽化边距）为：
- `PillSurface`：`PW = 168, PH = 52`
- `CardSurface`：`CW = 456, CH = 336`
- `SettingsSurface`：`SW = 760, SH = 540`

1. **胶囊初始与恢复坐标**：
   - 读取 `AppSettings::pillPosition`（默认 `offsetRight = 24, offsetTop = 48`）；
   - `pillX = clamp(wx + ww - PW - offsetRight, wx + 4, wx + ww - PW - 4)`；
   - `pillY = clamp(wy + offsetTop, wy + 4, wy + wh - PH - 4)`。
2. **卡片弹窗跟随吸附坐标（防屏幕边缘裁切）**：
   - 水平右边缘与胶囊右边缘对齐：`cardX = clamp(pillX + PW - CW, wx + 8, wx + ww - CW - 8)`；
   - 垂直默认在胶囊正下方留 `4px` 呼吸间距：`cardY = pillY + PH + 4`；
   - **底部翻转保护**：若用户把胶囊拖到了屏幕下半区导致 `cardY + CH > wy + wh - 8`，则自动向上弹出：`cardY = pillY - CH - 4`。
3. **系统托盘菜单动态联动**：
   每次 `ShellSnapshot` 更新时，`ShellCoordinator` 同步调用 `ISystemTray::setIcon`（未打卡暖色图标 vs 已打卡静默图标）与 `ISystemTray::updateMenu`：
   - `open_card`：`打开今日卡片`
   - `toggle_pill`：`minimizedToTray ? "恢复桌面悬浮窗" : "隐藏悬浮窗至托盘"`
   - `sep_1`：（分割线）
   - `open_footprint`：`足迹与缓冲槽（待推 N 张）`
   - `open_settings`：`接口与 Prompt 设置`
   - `sep_2`：（分割线）
   - `quit_app`：`退出 DailyCard`
