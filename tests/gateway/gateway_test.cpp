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

    // 429 transient retry -> succeeds on 2nd attempt with valid emit_search_plan tool_use
    const std::string validPlanBody = R"JSON({
      "id": "msg_1",
      "type": "message",
      "content": [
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

} // namespace dailycard::gateway::testing
