# 核心业务领域层设计方案（L3 Domain）

## 1. 模块定位与架构红线

本模块对应架构分层中的 **L3 核心业务领域层**，位于全系统的最内圈核心，负责承载 **DailyCard** 全部业务规则、状态机与知识策展管线编排。

- **归属路径**：
  - 公开实体与应用服务接口：`include/dailycard/domain/`
  - 对外依赖端口契约（Ports）：`include/dailycard/ports/`
  - 领域内部实现：`src/domain/`
- **架构铁律**：
  1. **零三方库与零 OS 污染**：`dc_domain` 编译目标仅链接 `dc_contracts` 与 C++17 标准库，**严禁引入 SQLite、JSON、HTTP、HTML 解析或任何操作系统头文件/条件编译宏**。
  2. **接口处校验，内部信任不变量**：在 `IDailyCardService` / `ISettingsService` 等公开接口入口及接收外部网关返回值的 `CardBatchValidator` 边界处执行严格合法性校验；进入领域私有方法后直接信任值对象不变量，不做层层冗余防御判空或吞错兜底。

```mermaid
flowchart LR
    subgraph Inbound["对上暴露应用服务接口 (供 L2 调用)"]
        IShell["IDailyCardService"]
        ISet["ISettingsService"]
        IPrm["IPromptService"]
        IHist["IHistoryService"]
    end

    subgraph DomainCore["src/domain/ 纯 C++17 业务实现"]
        Svc["DailyCardService (状态机与缓冲槽调度)"]
        Cycle["CycleCalculator (13:30 逻辑周期纯函数)"]
        Pipe["CuratorPipeline (提示词->搜索->筛选合成管线)"]
        Valid["CardBatchValidator (≤200字/结构/去重硬校验)"]
    end

    subgraph Outbound["对下抽象端口契约 Ports (由 L4/L5 实现)"]
        IRepo["ICardRepository / ICheckInRepository / IConfigRepository"]
        IAsset["IPromptStore / ISeedCardLoader"]
        IGate["ILlmClient / IWebSearchEngine / IContentExtractor"]
    end

    Inbound --> Svc
    Svc --> Cycle
    Svc --> Pipe
    Pipe --> Valid
    Svc --> IRepo
    Svc --> IAsset
    Pipe --> IRepo
    Pipe --> IAsset
    Pipe --> IGate
```

---

## 2. 领域纯值对象与不变量设计（`include/dailycard/domain/entities.hpp`）

所有跨模块传递的数据均为纯值 `struct`（无裸指针、无内部可变引用）：

<a id="review-seed-title-limit"></a>

> **评审意见（P2，待处理）｜标题长度与种子卡校验规则**
>
> 领域模型规定标题最多 30 字，种子加载器只明确检查正文字数。按 UTF-8 码点统计，现有 9 张种子卡中有 7 张标题超过 30 个码点，最长为 50。若将此口径用于硬校验，冷启动种子导入会失败。请统一标题上限、计数口径和种子数据，并明确种子加载与在线入库使用同一规则。[种子数据](../../resources/seed_cards.json)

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

// 领域不变量：stepIndex ∈ [1,3], stepTotal == 3, 50 <= charCount <= 200, id/title/body/topicKey 非空
struct Card {
    std::string id;
    std::string groupId;
    std::string domain;       // 如 "C++ · 异常安全与移动"
    int stepIndex{1};         // 1: 机制原理, 2: 边界陷阱, 3: 纵深权衡
    int stepTotal{3};
    std::string title;        // 追问式标题 (≤ 30 字)
    std::string body;         // 精炼正文 (可见字符 ≤ 200 字，支持 `code` 与 **bold**)
    std::size_t charCount{0}; // 剥离行内格式符后的 UTF-8 码点数
    std::string topicKey;     // 归一化主题语义键，如 "linux.epoll.et_nonblocking_eagain"
    std::string sourceUrl;
};

// 领域不变量：cards.size() == 3，且按 stepIndex 1 -> 2 -> 3 严格递增
struct CardGroup {
    std::string groupId;
    std::string domain;
    std::vector<Card> cards;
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

    bool isConfigured() const noexcept { return !baseUrl.empty() && !apiKey.empty(); }
};

struct SearchConfig {
    std::string searxngBaseUrl; // 可选互备 SearXNG 地址，留空走默认免 Key 通道
};

struct PillOffset {
    int right{24}; // 距可用工作区右边缘像素
    int top{48};   // 距可用工作区顶边缘像素
};

struct AppSettings {
    LlmConfig llm;
    SearchConfig search;
    std::string dailyResetTime{"13:30"}; // 严格满足 "HH:mm" (00:00 ~ 23:59)
    ThemeMode theme{ThemeMode::Light};
    PillOffset pillOffset{};
};

struct ShellSnapshot {
    std::string cycleId;              // 如 "2026-11-27_1330"
    bool checkedInToday{false};
    PillVisualState pillState{PillVisualState::Unchecked};
    bool minimizedToTray{false};
    bool cardVisible{false};
    std::optional<Card> currentCard;  // 缓冲槽队首卡片
    std::size_t bufferedCount{0};     // 当前缓冲槽未推送数量（水位目标 ≥ 9）
    std::size_t learnedTotalCount{0}; // 已打卡 + 已学过累计数量
    int streakDays{0};                // 累计完成打卡的周期总数
    bool isReplenishing{false};       // 后台是否正在抓取合成新批次
    std::optional<std::string> lastSyncError;
    ThemeMode theme{ThemeMode::Light};
    std::string dailyResetTime{"13:30"};
};

struct HistoryItem {
    Card card;
    ConsumeReason reason{ConsumeReason::CheckedIn};
    std::string consumedAtIso;
    std::string cycleId;
};

struct HistoryFilter {
    std::string keyword;
    std::string domain{"all"}; // "all" | "c++" | "linux"
    std::optional<ConsumeReason> reason;
    std::size_t limit{200};
};

struct PromptDocument {
    std::string content;
    bool isCustom{false};
};

struct SearchTopicPlan {
    std::string domain;
    std::string focusSummary;
    std::vector<std::string> searchQueries; // 每个方向 1~2 条检索式
};

struct ConnectionTestReport {
    bool ok{false};
    int latencyMs{0};
    std::string message;
};

} // namespace dailycard::domain
```

---

## 3. 对上应用服务契约与边界校验规范（`include/dailycard/domain/services.hpp`）

<a id="review-shell-state-ownership"></a>

> **评审意见（P2，待处理）｜窗口状态与像素坐标的层级归属**
>
> 领域应用服务提供窗口开关和托盘收纳接口，领域设置还包含以像素计的胶囊偏移。公约将窗口显隐和托盘联动交给 L2，并要求 L3 不感知窗口像素。请明确由 L2 持有窗口状态和映射界面快照，由持久层通过接口保存显示偏好，由 L3 发布打卡与周期状态。[项目公约 §3](../../AGENTS.md#3-架构分层与模块解耦规范)

```cpp
#pragma once
#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dailycard::domain {

class IDomainEventListener {
public:
    virtual ~IDomainEventListener() = default;
    virtual void onShellSnapshotUpdated(const ShellSnapshot& snapshot) = 0;
    virtual void onDailyCycleRollover(const ShellSnapshot& snapshot) = 0;
};

class IDailyCardService {
public:
    virtual ~IDailyCardService() = default;

    // 启动引导：数据库就绪检查 -> 空库导入 9 张种子卡 -> 对齐当前 13:30 周期 -> 启动周期巡检与低水位检查
    virtual VoidResult initialize() = 0;

    virtual Result<ShellSnapshot> getSnapshot() const = 0;
    virtual Result<ShellSnapshot> toggleCardVisible() = 0;
    virtual Result<ShellSnapshot> setCardVisible(bool visible) = 0;
    virtual Result<ShellSnapshot> setMinimizedToTray(
        bool minimized, std::optional<bool> openCardOnRestore = std::nullopt) = 0;

    // 三枚核心卡片交互按钮（入口处校验 cardId 非空且与队首一致）
    virtual Result<ShellSnapshot> markCardKnown(const std::string& cardId) = 0;
    virtual Result<ShellSnapshot> nextCardWithCheckIn(const std::string& cardId) = 0;
    virtual Result<ShellSnapshot> checkInAndCloseCard(const std::string& cardId) = 0;

    virtual Result<ShellSnapshot> triggerReplenish() = 0;
    virtual void subscribeEvents(std::shared_ptr<IDomainEventListener> listener) = 0;
};

class ISettingsService {
public:
    virtual ~ISettingsService() = default;
    virtual Result<AppSettings> getSettings() const = 0;
    // 入口校验：dailyResetTime 格式必须为合法 "HH:mm"，非空 URL 必须以 http(s):// 开头
    virtual Result<AppSettings> saveSettings(const AppSettings& settings) = 0;
    virtual VoidResult savePillOffset(const PillOffset& offset) = 0;
    virtual Result<ConnectionTestReport> testConnection(const LlmConfig& config,
                                                        const CancelToken& cancelToken) = 0;
};

class IPromptService {
public:
    virtual ~IPromptService() = default;
    virtual Result<PromptDocument> getPrompt() const = 0;
    // 入口校验：自定义 Prompt 去除首尾空白后长度需在 [50, 8000] 字符范围内
    virtual Result<PromptDocument> savePrompt(const std::string& content) = 0;
    virtual Result<PromptDocument> resetDefaultPrompt() = 0;
};

class IHistoryService {
public:
    virtual ~IHistoryService() = default;
    virtual Result<std::vector<HistoryItem>> listHistory(const HistoryFilter& filter) const = 0;
    virtual Result<ShellSnapshot> restoreCard(const std::string& cardId) = 0;
};

} // namespace dailycard::domain
```

---

## 4. 对下领域端口契约（`include/dailycard/ports/`）

L3 将对持久化与外部世界的依赖反转为以下纯虚接口，具体实现分属 L4 与 L5：

```cpp
// include/dailycard/ports/i_repositories.hpp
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
    virtual VoidResult consumeFrontCard(const std::string& cardId,
                                        domain::ConsumeReason reason,
                                        const std::string& cycleId,
                                        const std::string& consumedAtIso) = 0;
    virtual VoidResult restoreCardToFront(const std::string& cardId) = 0;
    virtual Result<std::size_t> countBufferedCards() = 0;
    virtual Result<std::size_t> countConsumedCards() = 0;
    virtual VoidResult appendCardGroups(const std::vector<domain::CardGroup>& groups) = 0;
    virtual Result<std::vector<domain::HistoryItem>> queryHistory(
        const domain::HistoryFilter& filter) = 0;
    virtual Result<std::vector<domain::TopicFingerprint>> listAllTopicFingerprints() = 0;
};

class ICheckInRepository {
public:
    virtual ~ICheckInRepository() = default;
    virtual Result<bool> isCycleCheckedIn(const std::string& cycleId) = 0;
    virtual VoidResult markCycleCheckedIn(const std::string& cycleId,
                                          const std::string& checkedAtIso) = 0;
    virtual Result<int> countTotalCheckedCycles() = 0;
    virtual Result<std::optional<std::string>> getLastObservedCycleId() = 0;
    virtual VoidResult setLastObservedCycleId(const std::string& cycleId) = 0;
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
    virtual Result<domain::PromptDocument> loadPrompt() = 0;
    virtual Result<domain::PromptDocument> saveCustomPrompt(const std::string& content) = 0;
    virtual Result<domain::PromptDocument> resetToDefault() = 0;
};

class ISeedCardLoader {
public:
    virtual ~ISeedCardLoader() = default;
    virtual Result<std::vector<domain::CardGroup>> loadSeedGroups() = 0;
};

} // namespace dailycard::ports
```

```cpp
// include/dailycard/ports/i_gateways.hpp
#pragma once
#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <cstddef>
#include <string>
#include <vector>

namespace dailycard::ports {

struct WebSearchHit {
    std::string title;
    std::string url;
    std::string snippet;
    int authorityWeight{0};
};

struct CleanWebDocument {
    std::string url;
    std::string title;
    std::string content;
};

class IWebSearchEngine {
public:
    virtual ~IWebSearchEngine() = default;
    virtual Result<std::vector<WebSearchHit>> search(const std::string& query,
                                                     const domain::SearchConfig& searchCfg,
                                                     std::size_t maxHits,
                                                     const CancelToken& cancelToken) = 0;
};

class IContentExtractor {
public:
    virtual ~IContentExtractor() = default;
    virtual Result<CleanWebDocument> fetchAndExtract(const std::string& url,
                                                     std::size_t maxChars,
                                                     const CancelToken& cancelToken) = 0;
};

class ILlmClient {
public:
    virtual ~ILlmClient() = default;
    virtual Result<domain::ConnectionTestReport> testConnection(
        const domain::LlmConfig& cfg, const CancelToken& cancelToken) = 0;

    virtual Result<std::vector<domain::SearchTopicPlan>> planTopics(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<domain::TopicFingerprint>& excludedFingerprints,
        const CancelToken& cancelToken) = 0;

    virtual Result<std::vector<domain::CardGroup>> synthesizeGroups(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<CleanWebDocument>& sourceDocs,
        const std::vector<domain::TopicFingerprint>& excludedFingerprints,
        const CancelToken& cancelToken) = 0;
};

} // namespace dailycard::ports
```

---

## 5. 核心领域逻辑与编排设计（`src/domain/`）

### 5.1 每日 `13:30` 打卡周期计算器（`CycleCalculator`）
- **输入**：`LocalDateTime now` 与已校验的重置时间 `(resetHour, resetMinute)`（默认 `13:30`）。
- **规则**：
  - 将当日已流逝分钟数 `nowMin = now.hour * 60 + now.minute` 与阈值 `resetMin = resetHour * 60 + resetMinute` 比较；
  - 若 `nowMin < resetMin`，通过标准公历日期前推算法（处理跨月、大小月及闰年 2 月）取前一日日期作为周期锚点日 `anchorDate`；否则取当日日期作为 `anchorDate`；
  - 输出格式：`YYYY-MM-DD_HHmm`（如 `2026-11-27 09:20` 在默认 `13:30` 规则下输出 `2026-11-26_1330`；同日 `13:30` 起输出 `2026-11-27_1330`）。
- **周期巡检行为**：每 15 秒对比 `currentCycleId` 与 `lastObservedCycleId`。若发生切换，重置 `minimizedToTray = false` 并触发 `onDailyCycleRollover`，确保即使午休期间锁屏或收纳在托盘，跨过 `13:30` 后也会自动在右上角恢复亮态提醒。

<a id="review-reset-time-change"></a>

> **评审意见（P2，待处理）｜修改重置时间后已打卡周期的归属**
>
> 周期 ID 包含重置时分，巡检按 ID 变化判断周期切换。用户在 14:00 已打卡后将重置时间从 13:30 改为 13:00，两个 ID 仍对应同一锚点日期，却会被判成新周期。请明确新设置何时生效、已有打卡如何归属，以及是否应登记另一个周期或唤醒胶囊。

### 5.2 三按钮状态变迁与缓冲水位触发规则

| 服务方法 | 事务操作顺序 | 打卡周期变更 | 窗口可视状态变更 | 水位补货触发条件 |
| :--- | :--- | :--- | :--- | :--- |
| `markCardKnown` | `consumeFrontCard(MarkedKnown)` | 不变 | 保持 `cardVisible = true` | 消费后 `bufferedCount < 9` 且 `llm.isConfigured()` |
| `nextCardWithCheckIn`| `consumeFrontCard(CheckedIn)` + `markCycleCheckedIn` | `checkedInToday = true` | 保持 `cardVisible = true` | 同上 |
| `checkInAndCloseCard`| `consumeFrontCard(CheckedIn)` + `markCycleCheckedIn` | `checkedInToday = true` | 置 `cardVisible = false` | 同上 |

<a id="review-replenish-after-config"></a>

> **评审意见（P1，待处理）｜保存有效配置后的低水位补货**
>
> 自动补货目前明确覆盖启动和消费。用户在未配置时读完种子卡后，保存 Key 只会发送 `settings.save`，空队列也没有下一次消费可触发检查。请将保存有效配置和补货任务结束纳入低水位检查，明确失败或取消时如何释放单飞标记，以及空槽如何恢复。[前端保存设置](../../web-ui/src/views/settingsView.ts)

### 5.3 `CuratorPipeline` 与 `CardBatchValidator` 策展筛选机制

1. **单飞防重入（Single-Flight Guard）**：由 `std::atomic<bool> isReplenishing_` 保证同一时刻最多仅有一个后台策展任务在运行。
2. **管线四步串联**：
   - **Step A（组装上下文）**：读取 `IPromptStore::loadPrompt()` 与 `ICardRepository::listAllTopicFingerprints()`（同时包含历史已学与当前缓冲槽内卡片指纹）。
   - **Step B（选题与检索词生成）**：调用 `ILlmClient::planTopics` 产出 3 个互不重叠的 C++ / Linux 中高难度切面。
   - **Step C（网页搜索与正文提取）**：遍历 3 个主题调用 `IWebSearchEngine::search` 并按 `authorityWeight` 降序调用 `IContentExtractor::fetchAndExtract`（每个主题提取最多 2 篇权威文档正文，单篇上限 `2400` 字；若个别 URL 提取失败则顺延尝试下一候选链接；若全部主题均无任何可用网页正文则中止本次管线并记录 `SearchEmptyResult`，**严禁无外部资料凭空裸生成**）。
   - **Step D（合成与 `CardBatchValidator` 边界筛选）**：
     - **组阶结构校验**：必须恰好 3 组，每组 3 张卡片且 `stepIndex` 为 `1, 2, 3`；
     - **UTF-8 可见字数硬校验**：剥离行内 `` ` `` 与 `**` 格式符后按 UTF-8 码点计数，每张卡片必须满足 `50 <= charCount <= 200`；
     - **防重复与防浅显筛查**：校验每张卡的 `topicKey` 与标题归一化指纹不与 `excludedFingerprints` 冲突，且批次内部 9 张卡的 `topicKey` 互异；
     - 校验全部通过后一次性调用 `ICardRepository::appendCardGroups` 入槽。

<a id="review-topic-evidence"></a>

> **评审意见（P1，待处理）｜每组生成卡片与网页证据的关联**
>
> 只有三个主题全部取证失败时流程才会中止，合成接口又接收扁平的正文列表。若仅一个主题获取正文，另外两组仍可能在缺少依据的情况下入库，`sourceUrl` 也可能指向本批未提取的页面。请保留主题与证据的关联，缺证据时重新检索、换题或终止本批，并在入库前校验每张卡的来源属于本组已提取的资料。

---

## 6. 单元测试要点（纯内存零外部依赖测试）

得益于彻底的构造器注入与接口隔离，`tests/domain/` 使用 `GMock` 对 `ICardRepository`、`ICheckInRepository`、`ILlmClient`、`IWebSearchEngine`、`IContentExtractor` 与 `FakeClock` 打桩，重点覆盖：
1. `13:29:59` → `13:30:00` 跨日、跨月、跨闰年边界下的 `CycleCalculator` 与自动唤醒事件；
2. 未打卡与已打卡状态下分别点击 `已学过`、`再来一个`、`打卡` 及 `restoreCard` 的精确快照变迁；
3. 冷启动空库自动装载 9 张种子卡，以及缓冲余量从 `9 -> 8` 时触发异步补货至 `17` 张的单飞防重入行为；
4. `CardBatchValidator` 对超过 `200` 字、缺阶、空正文及重复 `topicKey` 批次的拦截行为。
