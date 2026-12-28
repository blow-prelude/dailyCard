#include "dailycard/common/i_clock.hpp"
#include "dailycard/domain/card_text_policy.hpp"
#include "dailycard/pal/i_task_scheduler.hpp"
#include "domain/card_batch_validator.hpp"
#include "domain/curator_pipeline.hpp"
#include "domain/cycle_calculator.hpp"
#include "domain/daily_card_service.hpp"

#include <deque>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace dailycard::domain::testing {

namespace {

using ::testing::_;
using ::testing::Return;

std::string makeValidBody(const std::string& tag) {
    // Around 75 visible characters, well within [50, 200].
    return "针对 `" + tag + "` 的核心机制剖析：在并发与异常边界下必须保证**状态原子性**，避免半成功副作用与未定义行为产生破坏。";
}

CardGroup makeGroup(int idx, const std::string& sourceUrl) {
    const std::string gStr = std::to_string(idx);
    CardGroup g;
    g.groupId = "grp-" + gStr;
    g.domain = "C++ · 核心机制 " + gStr;
    for (int s = 1; s <= 3; ++s) {
        const std::string sStr = std::to_string(s);
        Card c;
        c.id = "card-" + gStr + "-" + sStr;
        c.groupId = g.groupId;
        c.domain = g.domain;
        c.stepIndex = s;
        c.stepTotal = 3;
        c.title = "为什么 std::vector 在场景 " + gStr + "." + sStr + " 下需要特殊保证？";
        c.body = makeValidBody(gStr + "_" + sStr);
        c.charCount = *CardTextPolicy::measureVisibleCodePoints(c.body);
        c.topicKey = "cpp.topic_" + gStr + ".step_" + sStr;
        c.sourceUrl = sourceUrl;
        g.cards.push_back(std::move(c));
    }
    return g;
}

std::vector<CardGroup> makeValidBatch(const std::string& u1,
                                      const std::string& u2,
                                      const std::string& u3) {
    return {makeGroup(1, u1), makeGroup(2, u2), makeGroup(3, u3)};
}

class FakeClock final : public IClock {
public:
    LocalDateTime current{2026, 11, 27, 14, 0, 0};
    std::string iso{"2026-11-27T06:00:00Z"};

    std::chrono::system_clock::time_point now() const override {
        return std::chrono::system_clock::now();
    }
    LocalDateTime localNow() const override { return current; }
    std::string utcNowIso8601() const override { return iso; }
};

class ManualTaskScheduler final : public pal::ITaskScheduler {
public:
    void postBackground(std::function<void()> task) override {
        bgQueue.push_back(std::move(task));
    }
    pal::TimerTaskId scheduleAfter(std::chrono::milliseconds,
                                   std::function<void()> task) override {
        const auto id = nextId++;
        timers[id] = std::move(task);
        return id;
    }
    pal::TimerTaskId scheduleEvery(std::chrono::milliseconds,
                                   std::function<void()> task) override {
        const auto id = nextId++;
        timers[id] = std::move(task);
        return id;
    }
    void cancelTimer(pal::TimerTaskId id) override { timers.erase(id); }
    void shutdown() override {
        bgQueue.clear();
        timers.clear();
    }

    void drainBackground() {
        while (!bgQueue.empty()) {
            auto fn = std::move(bgQueue.front());
            bgQueue.pop_front();
            fn();
        }
    }

    pal::TimerTaskId nextId{1};
    std::deque<std::function<void()>> bgQueue;
    std::map<pal::TimerTaskId, std::function<void()>> timers;
};

class InMemoryRepos final : public ports::ICardRepository,
                            public ports::ICheckInRepository,
                            public ports::IConfigRepository,
                            public ports::ISeedCardLoader,
                            public ports::IPromptStore {
public:
    std::deque<Card> buffered;
    std::vector<HistoryItem> history;
    std::set<std::string> checkedCycles;
    std::optional<std::string> lastObservedCycle;
    AppSettings settings;
    PromptCatalog promptCatalog{
        "builtin-practical",
        {
            {"builtin-practical",
             "工程实战进阶（初中级实用）",
             "内置实用进阶测试抓取提示词模板内容，面向初级工程师日常开发且确保长度超过五十个字符以满足统一规则。",
             true},
            {"builtin-deep",
             "底层深水区追问（中高阶面试）",
             "内置底层深水区测试抓取提示词模板内容，聚焦高阶底层机制且确保长度超过五十个字符以满足统一规则。",
             true},
        }};
    int nextCustomPromptIdx{1};

    Result<std::optional<Card>> peekFrontCard() override {
        if (buffered.empty()) {
            return std::optional<Card>{std::nullopt};
        }
        return std::optional<Card>{buffered.front()};
    }

    VoidResult consumeFrontCardAtomic(const ports::ConsumeFrontSpec& spec) override {
        if (buffered.empty()) {
            return fail(ErrorCode::NotFound, "InMemoryRepos", "Empty buffer");
        }
        if (buffered.front().id != spec.expectedCardId) {
            return fail(ErrorCode::InvalidArgument, "InMemoryRepos", "Front mismatch");
        }
        Card c = std::move(buffered.front());
        buffered.pop_front();
        history.push_back(HistoryItem{c, spec.reason, spec.consumedAtIso, spec.cycleId});
        if (spec.recordCycleCheckIn) {
            checkedCycles.insert(spec.cycleId);
        }
        return VoidResult::ok();
    }

    VoidResult restoreCardToFront(const std::string& cardId) override {
        for (auto it = history.begin(); it != history.end(); ++it) {
            if (it->card.id == cardId) {
                buffered.push_front(it->card);
                history.erase(it);
                return VoidResult::ok();
            }
        }
        return fail(ErrorCode::NotFound, "InMemoryRepos", "Card not in history");
    }

    Result<std::size_t> countBufferedCards() override { return buffered.size(); }
    Result<std::size_t> countConsumedCards() override { return history.size(); }

    VoidResult appendCardGroups(const std::vector<CardGroup>& groups) override {
        for (const auto& g : groups) {
            for (const auto& c : g.cards) {
                buffered.push_back(c);
            }
        }
        return VoidResult::ok();
    }

    Result<std::vector<HistoryItem>> queryHistory(const HistoryFilter&) override {
        return history;
    }

    Result<std::vector<TopicFingerprint>> listAllTopicFingerprints() override {
        std::vector<TopicFingerprint> out;
        for (const auto& c : buffered) {
            out.push_back({c.domain, c.topicKey, c.title});
        }
        for (const auto& h : history) {
            out.push_back({h.card.domain, h.card.topicKey, h.card.title});
        }
        return out;
    }

    Result<bool> isCycleCheckedIn(const std::string& cycleId) override {
        return checkedCycles.count(cycleId) > 0;
    }
    VoidResult markCycleCheckedIn(const std::string& cycleId, const std::string&) override {
        checkedCycles.insert(cycleId);
        return VoidResult::ok();
    }
    Result<int> countTotalCheckedCycles() override {
        return static_cast<int>(checkedCycles.size());
    }
    Result<std::optional<std::string>> getLatestCheckedCycleId() override {
        if (checkedCycles.empty()) {
            return std::optional<std::string>{std::nullopt};
        }
        return std::optional<std::string>{*checkedCycles.rbegin()};
    }
    Result<std::optional<std::string>> getLastObservedCycleId() override {
        return lastObservedCycle;
    }
    VoidResult setLastObservedCycleId(const std::string& cycleId) override {
        lastObservedCycle = cycleId;
        return VoidResult::ok();
    }

    Result<AppSettings> loadSettings() override { return settings; }
    VoidResult saveSettings(const AppSettings& s) override {
        settings = s;
        return VoidResult::ok();
    }

    Result<std::vector<CardGroup>> loadSeedGroups() override {
        return makeValidBatch("https://en.cppreference.com/1",
                              "https://man7.org/2",
                              "https://lwn.net/3");
    }

    Result<PromptCatalog> loadCatalog() override { return promptCatalog; }
    Result<PromptTemplate> loadActivePrompt() override {
        for (const auto& t : promptCatalog.templates) {
            if (t.id == promptCatalog.activeId) {
                return t;
            }
        }
        return promptCatalog.templates.front();
    }
    Result<PromptCatalog> selectActiveTemplate(const std::string& id) override {
        for (const auto& t : promptCatalog.templates) {
            if (t.id == id) {
                promptCatalog.activeId = id;
                return promptCatalog;
            }
        }
        return fail(ErrorCode::NotFound, "InMemoryRepos", "Prompt template not found");
    }
    Result<PromptCatalog> createCustomTemplate(const std::string& name,
                                               const std::string& content,
                                               bool setActive) override {
        const std::string id = "custom-" + std::to_string(nextCustomPromptIdx++);
        promptCatalog.templates.push_back(PromptTemplate{id, name, content, false});
        if (setActive) {
            promptCatalog.activeId = id;
        }
        return promptCatalog;
    }
    Result<PromptCatalog> updateCustomTemplate(const std::string& id,
                                               const std::string& name,
                                               const std::string& content) override {
        for (auto& t : promptCatalog.templates) {
            if (t.id == id) {
                if (t.isBuiltin) {
                    return fail(ErrorCode::InvalidArgument, "InMemoryRepos", "Built-in read-only");
                }
                t.name = name;
                t.content = content;
                return promptCatalog;
            }
        }
        return fail(ErrorCode::NotFound, "InMemoryRepos", "Prompt template not found");
    }
    Result<PromptCatalog> deleteCustomTemplate(const std::string& id) override {
        for (auto it = promptCatalog.templates.begin(); it != promptCatalog.templates.end(); ++it) {
            if (it->id == id) {
                if (it->isBuiltin) {
                    return fail(ErrorCode::InvalidArgument, "InMemoryRepos", "Built-in read-only");
                }
                promptCatalog.templates.erase(it);
                if (promptCatalog.activeId == id) {
                    promptCatalog.activeId = "builtin-practical";
                }
                return promptCatalog;
            }
        }
        return fail(ErrorCode::NotFound, "InMemoryRepos", "Prompt template not found");
    }
};

class MockWebSearchEngine : public ports::IWebSearchEngine {
public:
    MOCK_METHOD(Result<std::vector<ports::WebSearchHit>>,
                search,
                (const std::string&,
                 const SearchConfig&,
                 std::size_t,
                 const CancelToken&),
                (override));
};

class MockContentExtractor : public ports::IContentExtractor {
public:
    MOCK_METHOD(Result<ports::CleanWebDocument>,
                fetchAndExtract,
                (const std::string&, std::size_t, const CancelToken&),
                (override));
};

class MockLlmClient : public ports::ILlmClient {
public:
    MOCK_METHOD(Result<ConnectionTestReport>,
                testConnection,
                (const LlmConfig&, const CancelToken&),
                (override));
    MOCK_METHOD(Result<std::vector<SearchTopicPlan>>,
                planTopics,
                (const LlmConfig&,
                 const std::string&,
                 const std::vector<TopicFingerprint>&,
                 const CancelToken&),
                (override));
    MOCK_METHOD(Result<std::vector<CardGroup>>,
                synthesizeGroups,
                (const LlmConfig&,
                 const std::string&,
                 const std::vector<ports::TopicEvidenceBundle>&,
                 const std::vector<TopicFingerprint>&,
                 const CancelToken&),
                (override));
};

class RecordingListener final : public IDomainEventListener {
public:
    void onDomainSnapshotUpdated(const DomainSnapshot& snapshot) override {
        snapshots.push_back(snapshot);
    }
    void onDailyCycleRollover(const DomainSnapshot& snapshot) override {
        rollovers.push_back(snapshot);
    }

    std::vector<DomainSnapshot> snapshots;
    std::vector<DomainSnapshot> rollovers;
};

} // namespace

TEST(CycleCalculatorTest, HandlesResetCutoffLeapYearsAndYearBoundaries) {
    EXPECT_EQ(*CycleCalculator::computeAnchorCycleId({2026, 11, 27, 13, 29, 59}, "13:30"),
              "2026-11-26");
    EXPECT_EQ(*CycleCalculator::computeAnchorCycleId({2026, 11, 27, 13, 30, 0}, "13:30"),
              "2026-11-27");

    // Leap year Feb 29 vs non-leap year Feb 28
    EXPECT_EQ(*CycleCalculator::computeAnchorCycleId({2024, 3, 1, 8, 0, 0}, "13:30"),
              "2024-02-29");
    EXPECT_EQ(*CycleCalculator::computeAnchorCycleId({2026, 3, 1, 8, 0, 0}, "13:30"),
              "2026-02-28");

    // Jan 1 before reset -> Dec 31 of previous year
    EXPECT_EQ(*CycleCalculator::computeAnchorCycleId({2026, 1, 1, 9, 15, 0}, "13:30"),
              "2025-12-31");

    EXPECT_FALSE(CycleCalculator::parseResetTime("25:00").has_value());
    EXPECT_FALSE(CycleCalculator::parseResetTime("9:30").has_value());
}

TEST(CardBatchValidatorTest, EnforcesPerGroupEvidenceWhitelistAndLengthBounds) {
    ports::TopicEvidenceBundle b1{{"C++", "f1", {"q1"}},
                                  {{"https://en.cppreference.com/a", "A", "content A"}}};
    ports::TopicEvidenceBundle b2{{"Linux", "f2", {"q2"}},
                                  {{"https://man7.org/b", "B", "content B"}}};
    ports::TopicEvidenceBundle b3{{"C++", "f3", {"q3"}},
                                  {{"https://lwn.net/c", "C", "content C"}}};
    std::vector<ports::TopicEvidenceBundle> bundles{b1, b2, b3};

    auto validGroups = makeValidBatch(
        "https://en.cppreference.com/a", "https://man7.org/b", "https://lwn.net/c");
    auto okRes = CardBatchValidator::validateAndNormalizeBatch(validGroups, bundles, {});
    ASSERT_TRUE(okRes.has_value());
    EXPECT_EQ(okRes->size(), 3U);

    // Cross-topic or fabricated sourceUrl MUST fail validation
    auto crossUrlGroups = validGroups;
    crossUrlGroups[1].cards[0].sourceUrl = "https://en.cppreference.com/a"; // belongs to group 0, not group 1!
    auto badUrlRes = CardBatchValidator::validateAndNormalizeBatch(crossUrlGroups, bundles, {});
    ASSERT_FALSE(badUrlRes.has_value());
    EXPECT_EQ(badUrlRes.error().code, ErrorCode::ContentValidationFailed);

    // Body exceeding 200 visible code points MUST fail
    auto longBodyGroups = validGroups;
    longBodyGroups[0].cards[0].body = std::string(205, 'x');
    auto longRes = CardBatchValidator::validateAndNormalizeBatch(longBodyGroups, bundles, {});
    ASSERT_FALSE(longRes.has_value());
    EXPECT_EQ(longRes.error().code, ErrorCode::ContentValidationFailed);

    // Title exceeding 60 visible code points MUST fail
    auto longTitleGroups = validGroups;
    longTitleGroups[0].cards[0].title = std::string(61, 't');
    auto titleRes = CardBatchValidator::validateAndNormalizeBatch(longTitleGroups, bundles, {});
    ASSERT_FALSE(titleRes.has_value());
    EXPECT_EQ(titleRes.error().code, ErrorCode::ContentValidationFailed);

    // Intra-group shared topicKey across steps 1..3 (with distinct titles) auto-qualifies step suffix
    auto sharedGroupTopic = validGroups;
    for (auto& c : sharedGroupTopic[0].cards) {
        c.topicKey = "cpp.umap.rehash";
    }
    auto intraOk = CardBatchValidator::validateAndNormalizeBatch(sharedGroupTopic, bundles, {});
    ASSERT_TRUE(intraOk.has_value()) << intraOk.error().message;
    EXPECT_EQ((*intraOk)[0].cards[0].topicKey, "cpp.umap.rehash");
    EXPECT_EQ((*intraOk)[0].cards[1].topicKey, "cpp.umap.rehash.step2");
    EXPECT_EQ((*intraOk)[0].cards[2].topicKey, "cpp.umap.rehash.step3");

    // Cross-group duplicate topicKey MUST still fail
    auto crossGroupDup = validGroups;
    crossGroupDup[1].cards[0].topicKey = crossGroupDup[0].cards[0].topicKey;
    auto crossDupRes = CardBatchValidator::validateAndNormalizeBatch(crossGroupDup, bundles, {});
    ASSERT_FALSE(crossDupRes.has_value());
    EXPECT_EQ(crossDupRes.error().code, ErrorCode::ContentValidationFailed);
}

TEST(CuratorPipelineTest, UsesFallbackTopicAndAbortsWhenFewerThanThreeTopicsHaveEvidence) {
    auto repos = std::make_shared<InMemoryRepos>();
    auto search = std::make_shared<MockWebSearchEngine>();
    auto extractor = std::make_shared<MockContentExtractor>();
    auto llm = std::make_shared<MockLlmClient>();

    CuratorPipeline pipeline(repos, repos, llm, search, extractor, nullptr);

    AppSettings cfg;
    cfg.llm.baseUrl = "https://api.anthropic.com";
    cfg.llm.apiKey = "sk-ant-test";

    // Case 1: Only 1 topic gets documents -> MUST abort without calling synthesizeGroups!
    std::vector<SearchTopicPlan> threeTopics{
        {"C++", "t1", {"q1"}},
        {"Linux", "t2", {"q2"}},
        {"C++", "t3", {"q3"}},
    };
    EXPECT_CALL(*llm, planTopics(_, _, _, _)).WillOnce(Return(threeTopics));
    EXPECT_CALL(*search, search("q1", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{
            {"Doc1", "https://en.cppreference.com/d1", "snip", 40}}));
    EXPECT_CALL(*search, search("q2", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{}));
    EXPECT_CALL(*search, search("q3", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{}));
    EXPECT_CALL(*extractor, fetchAndExtract("https://en.cppreference.com/d1", _, _))
        .WillOnce(Return(ports::CleanWebDocument{
            "https://en.cppreference.com/d1", "Doc1", "Detailed C++ specification content"}));
    EXPECT_CALL(*llm, synthesizeGroups(_, _, _, _, _)).Times(0);

    auto abortRes = pipeline.runBatch(cfg, CancelToken{});
    ASSERT_FALSE(abortRes.has_value());
    EXPECT_EQ(abortRes.error().code, ErrorCode::ExtractionFailed);
    EXPECT_EQ(repos->buffered.size(), 0U);

    // Case 2: 4 candidate topics planned; topic #2 fails extraction, topic #4 rescues the batch!
    std::vector<SearchTopicPlan> fourTopics{
        {"C++", "t1", {"q1"}},
        {"Linux", "t2_dead", {"q2"}},
        {"C++", "t3", {"q3"}},
        {"Linux", "t4_backup", {"q4"}},
    };
    EXPECT_CALL(*llm, planTopics(_, _, _, _)).WillOnce(Return(fourTopics));
    EXPECT_CALL(*search, search("q1", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{
            {"D1", "https://en.cppreference.com/u1", "s", 40}}));
    EXPECT_CALL(*search, search("q2", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{
            {"Dead", "https://example.com/dead", "s", 0}}));
    EXPECT_CALL(*search, search("q3", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{
            {"D3", "https://man7.org/u3", "s", 40}}));
    EXPECT_CALL(*search, search("q4", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{
            {"D4", "https://lwn.net/u4", "s", 40}}));

    EXPECT_CALL(*extractor, fetchAndExtract("https://en.cppreference.com/u1", _, _))
        .WillOnce(Return(ports::CleanWebDocument{"https://en.cppreference.com/u1", "D1", "Body 1"}));
    EXPECT_CALL(*extractor, fetchAndExtract("https://example.com/dead", _, _))
        .WillOnce(Return(fail(ErrorCode::ExtractionFailed, "Mock", "Empty article")));
    EXPECT_CALL(*extractor, fetchAndExtract("https://man7.org/u3", _, _))
        .WillOnce(Return(ports::CleanWebDocument{"https://man7.org/u3", "D3", "Body 3"}));
    EXPECT_CALL(*extractor, fetchAndExtract("https://lwn.net/u4", _, _))
        .WillOnce(Return(ports::CleanWebDocument{"https://lwn.net/u4", "D4", "Body 4"}));

    auto synthesized = makeValidBatch(
        "https://en.cppreference.com/u1", "https://man7.org/u3", "https://lwn.net/u4");
    for (auto& g : synthesized) {
        g.groupId += "-online";
        for (auto& c : g.cards) {
            c.id += "-online";
            c.groupId = g.groupId;
            c.topicKey += ".online";
        }
    }
    EXPECT_CALL(*llm, synthesizeGroups(_, _, _, _, _))
        .WillOnce(Return(fail(ErrorCode::ContentValidationFailed, "Mock", "missing g3s3")))
        .WillOnce(Return(synthesized));

    auto okRes = pipeline.runBatch(cfg, CancelToken{});
    ASSERT_TRUE(okRes.has_value());
    EXPECT_EQ(repos->buffered.size(), 9U);
}

TEST(DailyCardAndSettingsServiceTest,
     ReplenishesAfterSavingConfigOnEmptyQueueAndPreservesCycleAcrossResetTimeEdits) {
    auto repos = std::make_shared<InMemoryRepos>();
    auto search = std::make_shared<MockWebSearchEngine>();
    auto extractor = std::make_shared<MockContentExtractor>();
    auto llm = std::make_shared<MockLlmClient>();
    auto clock = std::make_shared<FakeClock>();
    auto scheduler = std::make_shared<ManualTaskScheduler>();
    auto listener = std::make_shared<RecordingListener>();

    auto pipeline = std::make_shared<CuratorPipeline>(repos, repos, llm, search, extractor, nullptr);
    auto svc = std::make_shared<DailyCardService>(
        repos, repos, repos, repos, pipeline, clock, scheduler, nullptr);
    svc->subscribeEvents(listener);

    SettingsService settingsSvc(repos, llm, svc);

    ASSERT_TRUE(svc->initialize().has_value());
    auto initSnap = svc->getSnapshot();
    ASSERT_TRUE(initSnap.has_value());
    EXPECT_EQ(initSnap->bufferedCount, 9U);
    EXPECT_EQ(initSnap->cycleId, "2026-11-27");
    EXPECT_FALSE(initSnap->checkedInToday);

    // Consume 1st card with check-in at 14:00 under default 13:30 reset time
    auto c1Snap = svc->consumeCardWithCheckIn(initSnap->currentCard->id);
    ASSERT_TRUE(c1Snap.has_value());
    EXPECT_TRUE(c1Snap->checkedInToday);
    EXPECT_EQ(c1Snap->streakDays, 1);

    // Consume remaining 8 seed cards via markCardKnown while still unconfigured
    while (true) {
        auto cur = svc->getSnapshot();
        ASSERT_TRUE(cur.has_value());
        if (!cur->currentCard.has_value()) {
            break;
        }
        ASSERT_TRUE(svc->markCardKnown(cur->currentCard->id).has_value());
    }

    auto emptySnap = svc->getSnapshot();
    ASSERT_TRUE(emptySnap.has_value());
    EXPECT_EQ(emptySnap->bufferedCount, 0U);
    EXPECT_FALSE(emptySnap->currentCard.has_value());

    // Reject plaintext http:// LLM Base URL
    AppSettings insecureSettings = repos->settings;
    insecureSettings.llm.baseUrl = "http://proxy.example.com";
    insecureSettings.llm.apiKey = "sk-ant-123";
    auto badSave = settingsSvc.saveSettings(insecureSettings);
    ASSERT_FALSE(badSave.has_value());
    EXPECT_EQ(badSave.error().code, ErrorCode::InvalidArgument);

    // Change dailyResetTime from 13:30 -> 13:00 AND save valid HTTPS API key on empty queue!
    // Must preserve checkedInToday for 2026-11-27, NOT fire rollover, AND immediately replenish!
    EXPECT_CALL(*llm, planTopics(_, _, _, _))
        .WillOnce(Return(std::vector<SearchTopicPlan>{
            {"C++", "n1", {"nq1"}},
            {"Linux", "n2", {"nq2"}},
            {"C++", "n3", {"nq3"}},
        }));
    EXPECT_CALL(*search, search("nq1", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{{"A", "https://isocpp.org/a", "s", 40}}));
    EXPECT_CALL(*search, search("nq2", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{{"B", "https://kernel.org/b", "s", 40}}));
    EXPECT_CALL(*search, search("nq3", _, _, _))
        .WillOnce(Return(std::vector<ports::WebSearchHit>{{"C", "https://man7.org/c", "s", 40}}));
    EXPECT_CALL(*extractor, fetchAndExtract("https://isocpp.org/a", _, _))
        .WillOnce(Return(ports::CleanWebDocument{"https://isocpp.org/a", "A", "Doc A"}));
    EXPECT_CALL(*extractor, fetchAndExtract("https://kernel.org/b", _, _))
        .WillOnce(Return(ports::CleanWebDocument{"https://kernel.org/b", "B", "Doc B"}));
    EXPECT_CALL(*extractor, fetchAndExtract("https://man7.org/c", _, _))
        .WillOnce(Return(ports::CleanWebDocument{"https://man7.org/c", "C", "Doc C"}));

    auto freshBatch = makeValidBatch(
        "https://isocpp.org/a", "https://kernel.org/b", "https://man7.org/c");
    for (int i = 0; i < 3; ++i) {
        freshBatch[i].groupId = "fresh-g-" + std::to_string(i);
        for (int j = 0; j < 3; ++j) {
            freshBatch[i].cards[j].id = "fresh-c-" + std::to_string(i) + "-" + std::to_string(j);
            freshBatch[i].cards[j].groupId = freshBatch[i].groupId;
            freshBatch[i].cards[j].title =
                "新抓取追问主题 " + std::to_string(i) + "." + std::to_string(j) + " 的深层原因？";
            freshBatch[i].cards[j].topicKey =
                "fresh.topic_" + std::to_string(i) + "_" + std::to_string(j);
        }
    }
    EXPECT_CALL(*llm, synthesizeGroups(_, _, _, _, _)).WillOnce(Return(freshBatch));

    AppSettings validSettings;
    validSettings.llm.baseUrl = "https://api.anthropic.com";
    validSettings.llm.apiKey = "sk-ant-valid";
    validSettings.dailyResetTime = "13:00";

    const auto rolloversBefore = listener->rollovers.size();
    ASSERT_TRUE(settingsSvc.saveSettings(validSettings).has_value());
    EXPECT_EQ(listener->rollovers.size(), rolloversBefore);

    // Background replenish task must already be queued!
    ASSERT_FALSE(scheduler->bgQueue.empty());
    scheduler->drainBackground();

    auto recoveredSnap = svc->getSnapshot();
    ASSERT_TRUE(recoveredSnap.has_value());
    EXPECT_EQ(recoveredSnap->cycleId, "2026-11-27");
    EXPECT_TRUE(recoveredSnap->checkedInToday);
    EXPECT_EQ(recoveredSnap->bufferedCount, 9U);
    ASSERT_TRUE(recoveredSnap->currentCard.has_value());
    EXPECT_NE(recoveredSnap->currentCard->id.find("fresh-c-0-0"), std::string::npos);
    EXPECT_FALSE(recoveredSnap->isReplenishing);

    // Now move reset time LATER to 15:00 at 14:05: must NOT regress checked-in 2026-11-27!
    clock->current = {2026, 11, 27, 14, 5, 0};
    validSettings.dailyResetTime = "15:00";
    ASSERT_TRUE(settingsSvc.saveSettings(validSettings).has_value());
    auto afterLateReset = svc->getSnapshot();
    ASSERT_TRUE(afterLateReset.has_value());
    EXPECT_EQ(afterLateReset->cycleId, "2026-11-27");
    EXPECT_TRUE(afterLateReset->checkedInToday);

    // Advance clock to next day 15:00 -> now rolls over cleanly to 2026-11-28!
    clock->current = {2026, 11, 28, 15, 0, 0};
    svc->inspectCycleRollover();
    EXPECT_EQ(listener->rollovers.size(), rolloversBefore + 1U);
    EXPECT_EQ(listener->rollovers.back().cycleId, "2026-11-28");
    EXPECT_FALSE(listener->rollovers.back().checkedInToday);
}

TEST(PromptServiceTest, ValidatesBoundsManagesMultipleTemplatesAndFeedsSelectedTemplateToPipeline) {
    auto repos = std::make_shared<InMemoryRepos>();
    auto search = std::make_shared<MockWebSearchEngine>();
    auto extractor = std::make_shared<MockContentExtractor>();
    auto llm = std::make_shared<MockLlmClient>();

    CuratorPipeline pipeline(repos, repos, llm, search, extractor, nullptr);
    PromptService promptSvc(repos);

    auto cat = promptSvc.getCatalog();
    ASSERT_TRUE(cat.has_value());
    EXPECT_EQ(cat->activeId, "builtin-practical");
    EXPECT_EQ(cat->templates.size(), 2U);

    // Reject empty name, over-long name (> 40 chars), or short content (< 50 chars)
    const std::string validPromptBody =
        "你是一位注重日常实战的研发导师，专门面向初级工程师讲解容器生命周期、RAII、智能指针与网络套接字排障机制。";
    EXPECT_EQ(promptSvc.createTemplate("   ", validPromptBody, true).error().code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(promptSvc.createTemplate(std::string(41, 'n'), validPromptBody, true).error().code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(promptSvc.createTemplate("短模板", "太短的正文内容不足五十个字", true).error().code,
              ErrorCode::InvalidArgument);

    // Create and activate a custom template
    auto created = promptSvc.createTemplate("初级网络排障", validPromptBody, true);
    ASSERT_TRUE(created.has_value());
    ASSERT_EQ(created->templates.size(), 3U);
    const std::string customId = created->activeId;
    EXPECT_EQ(customId, "custom-1");

    // Verify CuratorPipeline uses the newly selected active prompt template content
    AppSettings cfg;
    cfg.llm.baseUrl = "https://api.anthropic.com";
    cfg.llm.apiKey = "sk-ant-test";

    EXPECT_CALL(*llm, planTopics(_, validPromptBody, _, _))
        .WillOnce(Return(fail(ErrorCode::Cancelled, "TestStop", "Verified prompt forwarding")));
    (void)pipeline.runBatch(cfg, CancelToken{});

    // Switch back to builtin-deep, then delete custom template
    ASSERT_TRUE(promptSvc.selectTemplate("builtin-deep").has_value());
    EXPECT_EQ(promptSvc.getCatalog()->activeId, "builtin-deep");
    ASSERT_TRUE(promptSvc.deleteTemplate(customId).has_value());
    EXPECT_EQ(promptSvc.getCatalog()->templates.size(), 2U);
}

} // namespace dailycard::domain::testing
