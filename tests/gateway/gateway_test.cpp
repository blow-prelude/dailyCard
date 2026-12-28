#include "gateway/anthropic_llm_client.hpp"
#include "gateway/composite_web_search_engine.hpp"
#include "gateway/lexbor_content_extractor.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

namespace dailycard::gateway::testing {

namespace {

using ::testing::_;
using ::testing::Invoke;
using ::testing::Return;

class MockHttpClient : public pal::IHttpClient {
public:
    MOCK_METHOD(Result<pal::HttpResponse>,
                execute,
                (const pal::HttpRequest&, const CancelToken&),
                (override));
};

} // namespace

TEST(AnthropicLlmClientTest, EnforcesHttpsDisablesRedirectsAndParsesToolUse) {
    auto http = std::make_shared<MockHttpClient>();
    AnthropicLlmClient client(http, nullptr, std::chrono::milliseconds(1));

    // Endpoint normalization + HTTPS enforcement
    EXPECT_FALSE(AnthropicLlmClient::normalizeMessagesEndpoint("http://api.example.com").has_value());
    EXPECT_EQ(*AnthropicLlmClient::normalizeMessagesEndpoint("https://api.anthropic.com/"),
              "https://api.anthropic.com/v1/messages");
    EXPECT_EQ(*AnthropicLlmClient::normalizeMessagesEndpoint("https://gw.example.com/v1"),
              "https://gw.example.com/v1/messages");
    EXPECT_EQ(*AnthropicLlmClient::normalizeMessagesEndpoint("https://gw.example.com/v1/messages"),
              "https://gw.example.com/v1/messages");

    domain::LlmConfig insecureCfg{"http://insecure-proxy.local", "sk-ant-123", "claude-sonnet-4-6"};
    EXPECT_CALL(*http, execute(_, _)).Times(0);
    auto insecureRes = client.testConnection(insecureCfg, CancelToken{});
    ASSERT_FALSE(insecureRes.has_value());
    EXPECT_EQ(insecureRes.error().code, ErrorCode::InvalidArgument);

    // Redirect (302) on credentialed endpoint MUST fail and followRedirects MUST be false!
    domain::LlmConfig httpsCfg{"https://api.anthropic.com", "sk-ant-valid", "claude-sonnet-4-6"};
    EXPECT_CALL(*http, execute(_, _))
        .WillOnce(Invoke([](const pal::HttpRequest& req, const CancelToken&)
                             -> Result<pal::HttpResponse> {
            EXPECT_FALSE(req.followRedirects);
            EXPECT_EQ(req.maxRedirects, 0);
            EXPECT_EQ(req.headers.at("x-api-key"), "sk-ant-valid");
            pal::HttpResponse r;
            r.statusCode = 302;
            return r;
        }));
    auto redirRes = client.planTopics(httpsCfg, "prompt", {}, CancelToken{});
    ASSERT_FALSE(redirRes.has_value());
    EXPECT_EQ(redirRes.error().code, ErrorCode::HttpStatusError);

    // 429 transient retry -> succeeds on 2nd attempt with thinking + emit_search_plan tool_use
    const std::string validPlanBody = R"JSON({
      "id": "msg_1",
      "type": "message",
      "stop_reason": "tool_use",
      "usage": {"input_tokens": 320, "output_tokens": 580},
      "content": [
        {
          "type": "thinking",
          "thinking": "Reasoning about non-overlapping C++ and Linux kernel deep-dive topics..."
        },
        {
          "type": "tool_use",
          "name": "emit_search_plan",
          "input": {
            "topics": [
              {"domain": "C++ · RAII", "focusSummary": "f1", "searchQueries": ["cppreference noexcept"]},
              {"domain": "Linux · epoll", "focusSummary": "f2", "searchQueries": ["man7 epoll_ctl"]},
              {"domain": "C++ · ABI", "focusSummary": "f3", "searchQueries": ["itanium cxx abi vtable"]}
            ]
          }
        }
      ]
    })JSON";

    pal::HttpResponse resp429;
    resp429.statusCode = 429;
    resp429.body = R"({"error":{"message":"rate limit"}})";

    pal::HttpResponse resp200;
    resp200.statusCode = 200;
    resp200.body = validPlanBody;

    EXPECT_CALL(*http, execute(_, _))
        .WillOnce(Return(resp429))
        .WillOnce(Return(resp200));

    auto planRes = client.planTopics(httpsCfg, "prompt", {}, CancelToken{});
    ASSERT_TRUE(planRes.has_value());
    ASSERT_EQ(planRes->size(), 3U);
    EXPECT_EQ((*planRes)[0].searchQueries[0], "cppreference noexcept");
}

TEST(AnthropicLlmClientTest, RetriesOnlyBeforeSendingTheModelRequest) {
    auto http = std::make_shared<MockHttpClient>();
    AnthropicLlmClient client(http, nullptr, std::chrono::milliseconds(1));
    domain::LlmConfig config{"https://model.example.org", "fixture", "test-model"};
    pal::HttpResponse success;
    success.statusCode = 200;
    EXPECT_CALL(*http, execute(_, _))
        .WillOnce(Return(Result<pal::HttpResponse>(
            fail(ErrorCode::ConnectionNotEstablished, "test", "connect timed out"))))
        .WillOnce(Return(success));
    auto recovered = client.testConnection(config, {});
    ASSERT_TRUE(recovered);
    EXPECT_TRUE(recovered->ok);

    EXPECT_CALL(*http, execute(_, _))
        .WillOnce(Return(Result<pal::HttpResponse>(
            fail(ErrorCode::NetworkUnreachable, "test", "response timed out"))));
    auto ambiguous = client.testConnection(config, {});
    ASSERT_TRUE(ambiguous);
    EXPECT_FALSE(ambiguous->ok);
}

TEST(AnthropicLlmClientTest, MapsNineRequiredSlotsToTheRightEvidenceAndRejectsMissingOrWrongSources) {
    auto http = std::make_shared<MockHttpClient>();
    AnthropicLlmClient client(http);
    domain::LlmConfig cfg{"https://example.invalid", "test-key", "test-model"};
    std::vector<ports::TopicEvidenceBundle> bundles;
    const std::string quote = "移动后目标指针接管原对象的所有权";
    std::string cards;
    for (int i = 1; i <= 3; ++i) {
        const auto group = "g" + std::to_string(i);
        bundles.push_back({{group, "topic", {}}, {{"https://example.org/" + group, "title", quote}}});
        for (int s = 1; s <= 3; ++s) {
            if (!cards.empty()) cards += ",";
            cards += "\"" + group + "s" + std::to_string(s) +
                     R"(":{"title":"Title","body":"Body","topicKey":"Key","evidence":")" +
                     quote + "\",\"source\":\"" + group + "d1\"}";
        }
    }
    bundles[0].documents.push_back({"https://example.org/alternate", "title",
                                    "示例中，移动后 `目标指针` 接管\n原对象的**所有权**。"});
    bundles[0].documents[0].content += "。旧指针可以在赋予新值后继续使用。";
    cards.replace(cards.find("g1d1"), 4, "g1d2");
    auto response = [](const std::string& slots) {
        pal::HttpResponse r;
        r.statusCode = 200;
        r.body = R"({"content":[{"type":"tool_use","name":"emit_curated_card_groups","input":{)" +
                 slots + "}}]}";
        return r;
    };
    auto wrong = cards;
    wrong.replace(wrong.find("g1d2"), 4, "g2d1");
    auto withQuote = [&](const std::string& replacement) {
        auto changed = cards;
        changed.replace(changed.find(quote), quote.size(), replacement);
        return response(changed);
    };
    EXPECT_CALL(*http, execute(_, _))
        .WillOnce(Invoke([&](const pal::HttpRequest& req, const CancelToken&) -> Result<pal::HttpResponse> {
            EXPECT_NE(req.body.find("\"g3s3\""), std::string::npos);
            EXPECT_NE(req.body.find("\"g1d2\""), std::string::npos);
            EXPECT_NE(req.body.find("\"evidence\""), std::string::npos);
            return response(cards);
        }))
        .WillOnce(Return(response(cards.substr(0, cards.rfind(",\"g3s3\"")))))
        .WillOnce(Return(response(wrong)))
        .WillOnce(Return(withQuote("移动后原有对象立刻销毁且所有引用都失效")))
        .WillOnce(Return(withQuote("旧指针可以在赋予新值后继续使用")))
        .WillOnce(Return(withQuote("所有权")));
    auto result = client.synthesizeGroups(cfg, "prompt", bundles, {}, {});
    ASSERT_TRUE(result);
    ASSERT_EQ(result->size(), 3U);
    for (const auto& group : *result) {
        ASSERT_EQ(group.cards.size(), 3U);
        EXPECT_EQ(group.cards[2].stepIndex, 3);
        EXPECT_EQ(group.cards[2].groupId, group.groupId);
    }
    EXPECT_EQ(result->front().cards.front().sourceUrl, "https://example.org/alternate");
    EXPECT_EQ(result->back().cards.back().sourceUrl, "https://example.org/g3");
    for (int i = 0; i < 5; ++i) {
        auto rejected = client.synthesizeGroups(cfg, "prompt", bundles, {}, {});
        ASSERT_FALSE(rejected);
        EXPECT_EQ(rejected.error().code, ErrorCode::ContentValidationFailed);
    }
}

TEST(CompositeWebSearchEngineTest, FindsActualSymbolsWhenSearchReturnsOnlyLandingPages) {
    auto http = std::make_shared<MockHttpClient>();
    CompositeWebSearchEngine engine(http);
    pal::HttpResponse index;
    index.statusCode = 200;
    index.body = R"(<html><body>
        <a href="/cpp/memory/unique_ptr"><tt>unique_ptr</tt></a>
        <a href="/cpp/memory/shared_ptr"><tt>shared_ptr</tt></a>
        <a href="/cpp/memory/unique_ptr/make_unique"><tt>make_unique&lt;&gt;()</tt></a>
        <a href="//other.example.com/cpp/bad">unique_ptr</a>
        <a href="/cpp/bad">unique_ptr_array</a>
        </body></html>)";
    EXPECT_CALL(*http, execute(_, _)).Times(3).WillRepeatedly(Invoke(
        [&](const pal::HttpRequest& req, const CancelToken&) -> Result<pal::HttpResponse> {
            EXPECT_EQ(req.url, "https://cppreference.cn/cpp/symbol_index");
            return index;
        }));
    auto hits = engine.search("cppreference unique_ptr release", {}, 6, {});
    ASSERT_TRUE(hits);
    ASSERT_EQ(hits->size(), 1U);
    EXPECT_EQ(hits->front().url, "https://cppreference.cn/cpp/memory/unique_ptr");
    auto qualified = engine.search("std::unique_ptr::release", {}, 6, {});
    ASSERT_TRUE(qualified);
    ASSERT_EQ(qualified->size(), 1U);
    EXPECT_EQ(qualified->front().url, hits->front().url);
    auto factory = engine.search("cppreference make_unique shared_ptr", {}, 6, {});
    ASSERT_TRUE(factory);
    ASSERT_EQ(factory->size(), 1U);
    EXPECT_EQ(factory->front().url, "https://cppreference.cn/cpp/memory/unique_ptr/make_unique");
    EXPECT_TRUE(CompositeWebSearchEngine::isBlacklistedUrl("https://zh.cppreference.com/%E9%A6%96%E9%A1%B5"));
    EXPECT_TRUE(CompositeWebSearchEngine::isBlacklistedUrl("https://cppreference.cn/cpp/language"));
}

TEST(CompositeWebSearchEngineTest, AvoidsDictionariesAndSignInPagesForAmbiguousSystemCalls) {
    EXPECT_TRUE(CompositeWebSearchEngine::isBlacklistedUrl("https://corp.dict.cn/close"));
    EXPECT_TRUE(CompositeWebSearchEngine::isBlacklistedUrl("https://www.deepl.com/en/write"));
    EXPECT_TRUE(CompositeWebSearchEngine::isBlacklistedUrl("https://iwrite.unipus.cn/system/login"));
    auto http = std::make_shared<MockHttpClient>();
    CompositeWebSearchEngine engine(http);
    pal::HttpResponse bing;
    bing.statusCode = 200;
    bing.body = R"(<html><body>
        <li class="b_algo"><h2><a href="https://example.com/tools">Linux lsof</a></h2></li>
        <li class="b_algo"><h2><a href="https://example.com/close">close 释义</a></h2></li>
        </body></html>)";
    EXPECT_CALL(*http, execute(_, _))
        .WillOnce(Return(pal::HttpResponse{}))
        .WillOnce(Invoke([&](const pal::HttpRequest& req, const CancelToken&) -> Result<pal::HttpResponse> {
            EXPECT_EQ(req.url, "https://cn.bing.com/search?q=lsof");
            return bing;
        }));
    auto hits = engine.search("close 返回值 EBADF fd 泄漏 lsof 排查", {}, 6, {});
    ASSERT_TRUE(hits);
    ASSERT_EQ(hits->size(), 1U);
    EXPECT_EQ(hits->front().title, "Linux lsof");
}

TEST(CompositeWebSearchEngineTest, BingFiltersUnrelatedResultsAndLooksUpTheSpecificTerm) {
    auto http = std::make_shared<MockHttpClient>();
    CompositeWebSearchEngine engine(http);
    pal::HttpResponse bing;
    bing.statusCode = 200;
    bing.body = R"(<html><body>
        <li class="b_algo"><h2><a href="https://example.com/linux">Linux downloads</a></h2></li>
        <li class="b_algo"><h2><a href="https://example.com/articles/1">TCP CLOSE_WAIT 详解</a></h2></li>
        </body></html>)";
    EXPECT_CALL(*http, execute(_, _))
        .WillOnce(Return(Result<pal::HttpResponse>(
            fail(ErrorCode::NetworkUnreachable, "test", "TLS handshake failed"))))
        .WillOnce(Invoke([&](const pal::HttpRequest& req, const CancelToken&) -> Result<pal::HttpResponse> {
            EXPECT_EQ(req.url, "https://cn.bing.com/search?q=close_wait");
            return bing;
        }));
    auto hits = engine.search("linux tcp close_wait", {}, 6, {});
    ASSERT_TRUE(hits);
    ASSERT_EQ(hits->size(), 1U);
    EXPECT_EQ(hits->front().url, "https://example.com/articles/1");
}

TEST(CompositeWebSearchEngineTest, FallsBackFromSearxngDecodesDdgAndWeightsAuthority) {
    auto http = std::make_shared<MockHttpClient>();
    CompositeWebSearchEngine engine(http, nullptr);

    const std::string ddgHtml = R"HTML(
    <html><body>
      <div class="result">
        <a class="result__a" href="https://blog.example.org/cpp-post">Generic Blog Post</a>
        <div class="result__snippet">Some blog text</div>
      </div>
      <div class="result">
        <a class="result__a" href="//duckduckgo.com/l/?uddg=https%3A%2F%2Fen.cppreference.com%2Fw%2Fcpp%2Futility%2Fmove_if_noexcept&rut=abc">std::move_if_noexcept</a>
        <div class="result__snippet">Authoritative reference</div>
      </div>
      <div class="result">
        <a class="result__a" href="https://www.youtube.com/watch?v=12345">Video Tutorial</a>
      </div>
      <div class="result">
        <a class="result__a" href="https://llvm.org/docs/LangRef.html">LLVM Language Reference</a>
      </div>
    </body></html>
    )HTML";

    pal::HttpResponse searxFail;
    searxFail.statusCode = 502;

    pal::HttpResponse ddgOk;
    ddgOk.statusCode = 200;
    ddgOk.body = ddgHtml;

    EXPECT_CALL(*http, execute(_, _))
        .WillOnce(Return(searxFail))
        .WillOnce(Return(ddgOk));

    domain::SearchConfig searchCfg;
    searchCfg.searxngBaseUrl = "https://searx.broken.example";

    auto hitsRes = engine.search("move_if_noexcept", searchCfg, 5, CancelToken{});
    ASSERT_TRUE(hitsRes.has_value()) << hitsRes.error().message;
    ASSERT_EQ(hitsRes->size(), 3U); // youtube blacklisted!

    // Sorted by authorityWeight: cppreference (+40) -> llvm.org (+20) -> blog.example.org (0)
    EXPECT_EQ((*hitsRes)[0].url, "https://en.cppreference.com/w/cpp/utility/move_if_noexcept");
    EXPECT_EQ((*hitsRes)[0].authorityWeight, 40);
    EXPECT_EQ((*hitsRes)[1].url, "https://llvm.org/docs/LangRef.html");
    EXPECT_EQ((*hitsRes)[1].authorityWeight, 20);
    EXPECT_EQ((*hitsRes)[2].url, "https://blog.example.org/cpp-post");
    EXPECT_EQ((*hitsRes)[2].authorityWeight, 0);

    // Also verify DuckDuckGo HTTP 202 (proxy exit IP challenged) falls back cleanly to Bing HTML
    pal::HttpResponse ddg202;
    ddg202.statusCode = 202;
    ddg202.body = "<html><body>Challenge</body></html>";

    pal::HttpResponse bing200;
    bing200.statusCode = 200;
    // u=a1aHR0cHM6Ly9tYW43Lm9yZy9saW51eC9tYW4tcGFnZXMvbWFuNy9lcG9sbC43Lmh0bWw decodes to
    // https://man7.org/linux/man-pages/man7/epoll.7.html
    bing200.body = R"HTML(
    <html><body><ol id="b_results">
      <li class="b_algo">
        <h2><a href="https://www.bing.com/ck/a?p=1&amp;u=a1aHR0cHM6Ly9tYW43Lm9yZy9saW51eC9tYW4tcGFnZXMvbWFuNy9lcG9sbC43Lmh0bWw&amp;ntb=1">epoll(7) man page</a></h2>
        <div class="b_caption"><p>Linux I/O event notification facility</p></div>
      </li>
    </ol></body></html>
    )HTML";

    EXPECT_CALL(*http, execute(_, _))
        .WillOnce(Return(ddg202))
        .WillOnce(Return(bing200));

    domain::SearchConfig defaultSearchCfg;
    auto bingHits = engine.search("epoll man7", defaultSearchCfg, 5, CancelToken{});
    ASSERT_TRUE(bingHits.has_value()) << bingHits.error().message;
    ASSERT_EQ(bingHits->size(), 1U);
    EXPECT_EQ((*bingHits)[0].url, "https://man7.org/linux/man-pages/man7/epoll.7.html");
    EXPECT_EQ((*bingHits)[0].authorityWeight, 40);
}

TEST(LexborContentExtractorTest, StripsNoiseAndPreservesInlineCodeMarkers) {
    const std::string sampleHtml = R"HTML(
    <!DOCTYPE html>
    <html>
      <head>
        <title>epoll(7) - Linux manual page</title>
        <style>.hidden { display: none; }</style>
        <script>console.log("analytics noise");</script>
      </head>
      <body>
        <nav>Top navigation links that must be stripped</nav>
        <aside class="sidebar">Sidebar ads and unrelated links</aside>
        <article>
          <h1>Edge-Triggered Starvation</h1>
          <p>When using edge-triggered mode (<code>EPOLLET</code>) with <code>epoll_wait</code>,
             applications must use nonblocking file descriptors and read or write until
             <code>EAGAIN</code> is returned, otherwise residual kernel buffer bytes will stall I/O.</p>
        </article>
        <footer>Copyright footer noise</footer>
      </body>
    </html>
    )HTML";

    auto docRes = LexborContentExtractor::extractFromHtml(
        "https://man7.org/linux/man-pages/man7/epoll.7.html", sampleHtml, 2400);
    ASSERT_TRUE(docRes.has_value()) << docRes.error().message;
    EXPECT_EQ(docRes->title, "epoll(7) - Linux manual page");
    EXPECT_NE(docRes->content.find("`EPOLLET`"), std::string::npos);
    EXPECT_NE(docRes->content.find("`EAGAIN`"), std::string::npos);
    EXPECT_EQ(docRes->content.find("Top navigation"), std::string::npos);
    EXPECT_EQ(docRes->content.find("analytics noise"), std::string::npos);
    EXPECT_EQ(docRes->content.find("Sidebar ads"), std::string::npos);
}

TEST(LexborContentExtractorTest, CppreferenceNavigationDoesNotConsumeTheDocumentBudget) {
    const std::string html = R"(<html><body><div id="mw-content-text">
        <div class="t-navbar">)" + std::string(300, 'x') + R"(</div>
        <p>std::unique_ptr represents exclusive ownership and destroys its object
           when the owning smart pointer goes out of scope.</p></div></body></html>)";
    auto doc = LexborContentExtractor::extractFromHtml(
        "https://cppreference.cn/cpp/memory/unique_ptr", html, 100);
    ASSERT_TRUE(doc);
    EXPECT_NE(doc->content.find("exclusive ownership"), std::string::npos);
    EXPECT_EQ(doc->content.find("xxxxx"), std::string::npos);
}

} // namespace dailycard::gateway::testing
