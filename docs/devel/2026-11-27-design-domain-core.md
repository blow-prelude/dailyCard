# 核心业务领域层设计方案（L3 Domain）

## 1. 模块定位与架构红线

本模块对应架构分层中的 **L3 核心业务领域层**，位于全系统的最内圈核心，负责承载 **DailyCard** 全部业务规则、逻辑打卡周期状态机、双水位缓冲池调度与知识策展管线编排。

- **归属路径**：
  - 公开实体、纯函数策略与应用服务接口：`include/dailycard/domain/`
  - 对外依赖端口契约（Ports）：`include/dailycard/ports/`
  - 领域内部实现：`src/domain/`
- **架构铁律**：
  1. **零三方库与零 OS 污染**：`dc_domain` 编译目标仅链接 `dc_contracts` 与 C++17 标准库，**严禁引入 SQLite、JSON、HTTP、HTML 解析或任何操作系统头文件/条件编译宏，严禁感知窗口显隐与屏幕像素坐标**。
  2. **接口处校验，内部信任不变量**：在 `IDailyCardService` / `ISettingsService` 等公开接口入口及接收外部网关/种子文件的 `CardBatchValidator` 边界处执行严格合法性校验；进入领域私有方法后直接信任值对象不变量，不做层层冗余防御判空或吞错兜底。

```mermaid
flowchart LR
    subgraph Inbound["对上暴露应用服务接口 (供 L2 调用)"]
        IShell["IDailyCardService"]
        ISet["ISettingsService"]
        IPrm["IPromptService"]
        IHist["IHistoryService"]
    end

    subgraph DomainCore["src/domain/ 纯 C++17 业务实现"]
        Svc["DailyCardService (领域状态机与低水位补货协调)"]
        Cycle["CycleCalculator (锚点日周期纯函数)"]
        Pipe["CuratorPipeline (逐主题取证与合成管线)"]
        Valid["CardBatchValidator (同口径字数/结构/来源白名单/去重硬校验)"]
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

## 2. 领域纯值对象与统一内容规格（`include/dailycard/domain/entities.hpp`）

### 2.1 纯领域状态与窗口状态物理分离
严格遵循《`AGENTS.md`》§3.1 职责边界：
- **L3 领域层不持有任何窗口显隐或像素坐标**：`DomainSnapshot` 仅表达打卡周期、队首卡片、缓冲余量、补货状态与单调递增的领域版本号 `domainRevision`；`AppSettings` 仅包含模型配置、搜索源、每日刷新时刻与主题偏好。
- **L2 表现层持有窗口状态与界面快照合成**：窗口开关（`cardVisible`）、托盘收纳（`minimizedToTray`）与胶囊屏幕边缘偏移像素均归属 L2 `ShellCoordinator`（其中像素与托盘偏好由 L4 `ports::IShellPreferencesStore` 直接持久化）。

### 2.2 统一标题与正文计数规则（种子卡加载与在线合成同口径）
由于 C++ / Linux 追问标题常包含标准库符号与系统调用名（如 `std::shared_ptr<Base>`、`SO_REUSEPORT`，每个 ASCII 字母计 1 个 UTF-8 码点），**冷启动种子卡加载（`JsonSeedCardLoader`）与在线策展入库（`CardBatchValidator`）共享同一套度量与校验规则**（`domain/card_text_policy.hpp`）：
- **归一化度量函数 `measureVisibleCodePoints(text)`**：先剥离行内反引号 `` ` `` 与加粗双星号 `**` 格式标记，去除首尾空白后统计合法 UTF-8 码点数（非法 UTF-8 字节序列直接判定校验失败）。
- **单卡标题硬规则**：非空，且可见 UTF-8 码点数满足 **`1 <= titleCodePoints <= 60`**（涵盖现有 9 张标杆种子卡 `28~50` 码点范围与英文标识符追问句式）。
- **单卡正文硬规则**：非空，且可见 UTF-8 码点数满足 **`50 <= charCount <= 200`**。

```cpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dailycard::domain {

enum class PillVisualState { Unchecked, CheckedIn, Unconfigured, SyncError };
enum class ThemeMode { Light, Dark, System };
enum class ConsumeReason { CheckedIn, MarkedKnown };
enum class SettingsTab { Config, Prompt, Footprint };

// 领域不变量：stepIndex ∈ [1,3], stepTotal == 3,
//            1 <= visibleCodePoints(title) <= 60,
//            50 <= charCount <= 200, id/groupId/domain/topicKey 非空
struct Card {
    std::string id;
    std::string groupId;
    std::string domain;       // 如 "C++ · 异常安全与移动"
    int stepIndex{1};         // 1: 机制原理, 2: 边界陷阱, 3: 纵深权衡
    int stepTotal{3};
    std::string title;        // 追问式标题 (可见码点 1..60)
    std::string body;         // 精炼正文 (可见码点 50..200，支持 `code` 与 **bold**)
    std::size_t charCount{0}; // 剥离行内格式符后的 UTF-8 码点数
    std::string topicKey;     // 归一化主题语义键，如 "linux.epoll.et_nonblocking_eagain"
    std::string sourceUrl;    // 权威来源 URL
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
    std::string baseUrl{"https://api.anthropic.com"}; // 带凭据请求强制要求 https://
    std::string apiKey;
    std::string model{"claude-sonnet-4-6"};

    bool isConfigured() const noexcept { return !baseUrl.empty() && !apiKey.empty(); }
};

struct SearchConfig {
    std::string searxngBaseUrl; // 可选互备 SearXNG 地址，留空走默认免 Key 通道
};

struct AppSettings {
    LlmConfig llm;
    SearchConfig search;
    std::string dailyResetTime{"13:30"}; // 严格满足 "HH:mm" (00:00 ~ 23:59)
    ThemeMode theme{ThemeMode::Light};
};

// 纯领域状态快照（不含窗口显隐或像素坐标）
struct DomainSnapshot {
    std::uint64_t domainRevision{0};  // 领域层单调递增状态序号，供 L2 丢弃乱序旧事件
    std::string cycleId;              // 锚点日期格式 "YYYY-MM-DD"，如 "2026-11-27"
    bool checkedInToday{false};
    PillVisualState pillState{PillVisualState::Unchecked};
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

```cpp
#pragma once
#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <memory>
#include <string>
#include <vector>

namespace dailycard::domain {

class IDomainEventListener {
public:
    virtual ~IDomainEventListener() = default;
    virtual void onDomainSnapshotUpdated(const DomainSnapshot& snapshot) = 0;
    virtual void onDailyCycleRollover(const DomainSnapshot& snapshot) = 0;
};

class IDailyCardService {
public:
    virtual ~IDailyCardService() = default;

    // 启动引导：空库校验导入 9 张种子卡 -> 对齐当前锚点周期 -> 启动 15s 周期巡检与低水位检查
    virtual VoidResult initialize() = 0;

    virtual Result<DomainSnapshot> getSnapshot() const = 0;

    // 核心卡片消费动作（入口校验 cardId 非空，底层原子校验实际队首并按动作幂等登记打卡周期）
    virtual Result<DomainSnapshot> markCardKnown(const std::string& cardId) = 0;
    virtual Result<DomainSnapshot> consumeCardWithCheckIn(const std::string& cardId) = 0;

    virtual Result<DomainSnapshot> triggerReplenish() = 0;
    virtual void subscribeEvents(std::shared_ptr<IDomainEventListener> listener) = 0;
};

class ISettingsService {
public:
    virtual ~ISettingsService() = default;
    virtual Result<AppSettings> getSettings() const = 0;
    // 入口校验：dailyResetTime 格式为合法 "HH:mm"；
    //          llm.baseUrl 非空时必须以 "https://" 开头（严禁明文 HTTP 传输凭据）；
    //          searxngBaseUrl 非空时必须以 "http://" 或 "https://" 开头。
    // 保存成功后：立即对齐活跃打卡周期、刷新领域快照，并在低水位且已配置 Key 时自动触发补货。
    virtual Result<AppSettings> saveSettings(const AppSettings& settings) = 0;
    virtual Result<ConnectionTestReport> testConnection(const LlmConfig& config,
                                                        const CancelToken& cancelToken) = 0;
};

class IPromptService {
public:
    virtual ~IPromptService() = default;
    virtual Result<PromptDocument> getPrompt() const = 0;
    // 入口校验：自定义 Prompt 去除首尾空白后长度需在 [50, 8000] UTF-8 码点范围内
    virtual Result<PromptDocument> savePrompt(const std::string& content) = 0;
    virtual Result<PromptDocument> resetDefaultPrompt() = 0;
};

class IHistoryService {
public:
    virtual ~IHistoryService() = default;
    virtual Result<std::vector<HistoryItem>> listHistory(const HistoryFilter& filter) const = 0;
    virtual Result<DomainSnapshot> restoreCard(const std::string& cardId) = 0;
};

} // namespace dailycard::domain
```

---

## 4. 对下领域端口契约（`include/dailycard/ports/`）

L3 将持久化与外部知识网关依赖反转为纯虚端口（此外 `i_shell_preferences_store.hpp` 为 L2 ↔ L4 显示偏好提供端口契约）：

```cpp
// include/dailycard/ports/i_repositories.hpp
#pragma once
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <optional>
#include <string>
#include <vector>

namespace dailycard::ports {

struct ConsumeFrontSpec {
    std::string expectedCardId;
    domain::ConsumeReason reason{domain::ConsumeReason::CheckedIn};
    std::string cycleId;
    std::string consumedAtIso;
    bool recordCycleCheckIn{false}; // true 时在同一事务内原子写入 checkin_cycles
};

class ICardRepository {
public:
    virtual ~ICardRepository() = default;
    virtual Result<std::optional<domain::Card>> peekFrontCard() = 0;
    virtual VoidResult consumeFrontCardAtomic(const ConsumeFrontSpec& spec) = 0;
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
    virtual Result<std::optional<std::string>> getLatestCheckedCycleId() = 0;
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

// 绑定单个检索主题与其成功提取的权威网页证据（1 <= documents.size() <= 2）
struct TopicEvidenceBundle {
    domain::SearchTopicPlan topic;
    std::vector<CleanWebDocument> documents;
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

    // 规划候选检索主题（支持返回 3~4 个互不重叠主题，供管线凑满 3 组有效网页证据）
    virtual Result<std::vector<domain::SearchTopicPlan>> planTopics(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<domain::TopicFingerprint>& excludedFingerprints,
        const CancelToken& cancelToken) = 0;

    // 严格按 3 组 TopicEvidenceBundle 一一对应生成 3 组卡片
    virtual Result<std::vector<domain::CardGroup>> synthesizeGroups(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<TopicEvidenceBundle>& evidenceBundles,
        const std::vector<domain::TopicFingerprint>& excludedFingerprints,
        const CancelToken& cancelToken) = 0;
};

} // namespace dailycard::ports
```

---

## 5. 核心领域逻辑与编排设计（`src/domain/`）

### 5.1 锚点日打卡周期计算器与修改重置时间的归属规则（`CycleCalculator`）
- **锚点日 `cycleId` 格式（`YYYY-MM-DD`）**：
  - 将当日流逝分钟数 `nowMin = now.hour * 60 + now.minute` 与重置阈值 `resetMin = resetHour * 60 + resetMinute`（默认 `13:30`）比较；
  - 若 `nowMin < resetMin`，通过公历前推算法（处理跨月、大小月及闰年 2 月）取前一日作为锚点日；否则取当日作为锚点日；
  - 输出标准日期字符串 **`YYYY-MM-DD`**（不再拼接 `_HHmm` 后缀，保证同一逻辑日无论用户调整重置时分如何变化，都指向同一个周期主键）。
- **修改 `dailyResetTime` 时的打卡归属与防误唤醒规则**：
  新设置保存后**立即生效**，按 `candidateCycleId = computeCycleId(localNow, newResetTime)` 对齐活跃周期：
  1. **同锚点日微调**（如 `14:00` 已打卡后将 `13:30` 改为 `13:00`）：`candidateCycleId` 仍为 `"2026-11-27"`，等于 `lastObservedCycleId`，当日已打卡状态 `isCycleCheckedIn("2026-11-27") == true` 原样保留，不额外登记新周期，也不触发唤醒。
  2. **重置时刻前移跨越当前挂钟**（如 `14:00` 时将 `15:00` 改为 `13:00`）：`candidateCycleId` 从 `"2026-11-26"` 前进至 `"2026-11-27"`（`candidateCycleId > lastObservedCycleId`），立即切换至新周期 `"2026-11-27"`；若该周期尚未打卡，触发 `onDailyCycleRollover` 唤醒胶囊。
  3. **重置时刻后移晚于当前挂钟**（如 `14:05` 时将 `13:30` 改为 `15:00`，此时 `candidateCycleId = "2026-11-26"`）：
     - 若 `"2026-11-27"` **已打卡**（`latestCheckedCycleId >= "2026-11-27"`）：遵循周期不回退已打卡日原则，`activeCycleId = std::max(candidateCycleId, latestCheckedCycleId)` 保持 `"2026-11-27"`（维持已打卡态，当日 `15:00` 到达时不会二次要求打卡，次日 `15:00` 正常进入 `"2026-11-28"`）；
     - 若 `"2026-11-27"` **未打卡**：将 `lastObservedCycleId` 对齐至 `"2026-11-26"`（当下不触发误唤醒），待当日 `15:00` 到达时自然跨入 `"2026-11-27"` 并准点唤醒胶囊。
- **15s 挂钟巡检**：仅当计算出的 `effectiveCycleId > lastObservedCycleId` 时更新 `lastObservedCycleId`，并在 `!checkedInToday` 时触发 `onDailyCycleRollover`。

### 5.2 动作变迁与全闭环低水位补货状态机

1. **三类用户动作变迁**：
   - `markCardKnown(cardId)`：调用 `consumeFrontCardAtomic({cardId, MarkedKnown, cycleId, nowIso, recordCycleCheckIn=false})` → 不改变 `checkedInToday`；
   - `consumeCardWithCheckIn(cardId)`（供 L2 `card.nextWithCheckIn` 与 `card.checkInAndClose` 共用）：调用 `consumeFrontCardAtomic({cardId, CheckedIn, cycleId, nowIso, recordCycleCheckIn=true})` → 同一 SQLite 事务内完成出列与 `checkin_cycles` 幂等落库（L2 根据具体 RPC 方法决定保持或收起卡片弹窗）。
2. **低水位补货检查全景触发点（`maybeTriggerReplenish`）**：
   在以下 **4 类时机**均统一评估 `bufferedCount < 9 && settings.llm.isConfigured()`：
   - **应用冷/热启动**（`initialize()` 完成种子检查后）；
   - **任意卡片消费后**（`markCardKnown` / `consumeCardWithCheckIn`）；
   - **保存有效设置后**（`ISettingsService::saveSettings()`：解决用户未配 Key 读空 9 张种子卡后，首次填入有效 API Key 时的空槽自动恢复问题！同时清除旧 `lastSyncError` 并立即发布新 `DomainSnapshot`）；
   - **上一轮补货成功收尾时**（若后台补货入库后因期间用户连续消费仍使 `bufferedCount < 9`，且未取消，自动续接下一轮补货直至水位 `>= 9`）。
3. **单飞标记释放与空槽恢复保障**：
   - 后台任务入口使用 RAII `ScopeExit` 守卫：无论正常入库、外部网关返回 `Error` 还是 `CancelToken` 触发取消，退出前必然将 `isReplenishing_` 置回 `false` 并广播最新 `DomainSnapshot`；
   - 若补货失败，记录 `lastSyncError`（不再盲目死循环重试以免耗尽配额；用户点击手动补货、重存配置或下次周期巡检/操作均可再次发起）；
   - 若缓冲槽此前已空（`currentCard == std::nullopt`），一旦 `appendCardGroups` 成功写入 9 张新卡，任务收尾构造并广播的 `DomainSnapshot` 会自动通过 `peekFrontCard()` 填充新的 `currentCard`，前端无需重启即可无缝恢复今日卡片展示。

### 5.3 `CuratorPipeline` 逐主题取证与 `CardBatchValidator` 来源白名单硬校验

1. **Step A（组装上下文）**：读取 `IPromptStore::loadPrompt()` 与 `ICardRepository::listAllTopicFingerprints()`（覆盖历史已学 + 当前缓冲槽内卡片指纹）。
2. **Step B（候选主题规划）**：调用 `ILlmClient::planTopics` 规划 `3~4` 个互不重叠的 C++ / Linux 中高难度切面（含第 4 个备选主题以应对个别冷门检索词无结果场景）。
3. **Step C（逐主题独立取证与绑定）**：
   - 按顺序遍历候选 `SearchTopicPlan`，针对单个主题依次执行其 `searchQueries`，按 `authorityWeight` 降序去重候选 URL，调用 `IContentExtractor::fetchAndExtract` 直至为该主题收集满 `1~2` 篇有效 `CleanWebDocument`（单篇上限 `2400` 字）；
   - 若某候选主题提取到的有效文档数为 `0`，丢弃该无证据主题并启用备选主题；
   - 一旦凑齐 **3 组均具备 `>= 1` 篇真实网页正文的 `TopicEvidenceBundle`** 即进入合成阶段；若遍历完全部候选主题后有效 `TopicEvidenceBundle` 不足 `3` 组，**立即中止整批管线**并返回 `SearchEmptyResult` / `ExtractionFailed`，**绝不允许任何一组卡片在缺乏对应网页证据的情况下裸生成入库**。
4. **Step D（绑定证据合成与 `CardBatchValidator` 四重硬校验）**：
   调用 `ILlmClient::synthesizeGroups(cfg, prompt, evidenceBundles, excludedFingerprints, token)` 后，执行全量校验：
   - **组阶结构校验**：`groups.size() == 3`（与 `evidenceBundles[0..2]` 一一对应），每组 `cards.size() == 3` 且 `stepIndex` 严格为 `1, 2, 3`；
   - **同口径标题与正文长度硬校验**：每张卡满足 `1 <= visibleCodePoints(title) <= 60` 且 `50 <= visibleCodePoints(body) <= 200`；
   - **来源 URL 归属白名单校验**：第 `g` 组（`g ∈ {0,1,2}`）内每张卡的 `card.sourceUrl` 必须非空，且**精确命中 `evidenceBundles[g].documents` 中某篇已提取文档的 `url`**（杜绝模型编造虚假链接或跨主题张冠李戴）；
   - **双池与批内去重校验**：每张卡的归一化 `topicKey` 与标题指纹既不命中 `excludedFingerprints`，也在本批 9 张卡内部两两互异；
   - 全部通过后调用 `ICardRepository::appendCardGroups` 单事务原子入槽。

---

## 6. 单元测试要点（纯内存零外部依赖测试）

`tests/domain/` 使用 `GMock` 对仓储、网关与 `FakeClock` 打桩，重点覆盖：
1. `13:29:59` → `13:30:00` 跨日、跨月、跨闰年边界下的 `CycleCalculator`，以及已打卡后将重置时间改为 `13:00` / `15:00` 时打卡归属不丢失、不误唤醒；
2. 冷启动空库装载 9 张种子卡（验证全部 9 张真实种子标题与正文字数通过同一校验器）；
3. 空槽无 Key 状态下调用 `saveSettings` 填入有效 HTTPS 配置后，自动触发后台补货并恢复 `currentCard`，以及任务失败/取消时 `isReplenishing` 必然释放；
4. `CuratorPipeline` 某主题无网页证据时启用备选主题或整批中止，以及 `CardBatchValidator` 对超 `200` 字、超 `60` 字标题、未在 `evidenceBundles[g]` 白名单内的 `sourceUrl`、重复 `topicKey` 的精确拦截。
