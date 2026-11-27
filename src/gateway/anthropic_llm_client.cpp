#include "gateway/anthropic_llm_client.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include <cctype>
#include <nlohmann/json.hpp>
#include <sstream>
#include <thread>

namespace dailycard::gateway {

namespace {

bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

bool endsWith(std::string_view text, std::string_view suffix) noexcept {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string extractRemoteErrorMessage(std::string_view body, int statusCode) {
    const nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
    if (!j.is_discarded() && j.is_object()) {
        if (j.contains("error") && j["error"].is_object() &&
            j["error"].contains("message") && j["error"]["message"].is_string()) {
            return j["error"]["message"].get<std::string>();
        }
        if (j.contains("message") && j["message"].is_string()) {
            return j["message"].get<std::string>();
        }
    }
    return "Anthropic API returned HTTP " + std::to_string(statusCode);
}

bool sleepCancellable(std::chrono::milliseconds duration, const CancelToken& cancelToken) {
    const auto deadline = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < deadline) {
        if (cancelToken.isCancelled()) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return !cancelToken.isCancelled();
}

std::string formatExcludedFingerprints(
    const std::vector<domain::TopicFingerprint>& excludedFingerprints) {
    if (excludedFingerprints.empty()) {
        return "（当前暂无历史记录）";
    }
    std::ostringstream oss;
    const std::size_t cap = std::min<std::size_t>(excludedFingerprints.size(), 250U);
    for (std::size_t i = 0; i < cap; ++i) {
        const auto& fp = excludedFingerprints[i];
        oss << "- [" << fp.domain << "] " << fp.topicKey << " | " << fp.title << "\n";
    }
    return oss.str();
}

const nlohmann::json* findToolUseInput(const nlohmann::json& respRoot,
                                       std::string_view expectedToolName) {
    if (!respRoot.is_object() || !respRoot.contains("content") ||
        !respRoot["content"].is_array()) {
        return nullptr;
    }
    for (const auto& block : respRoot["content"]) {
        if (!block.is_object()) {
            continue;
        }
        if (block.value("type", std::string{}) == "tool_use" &&
            block.value("name", std::string{}) == expectedToolName &&
            block.contains("input") && block["input"].is_object()) {
            return &block["input"];
        }
    }
    return nullptr;
}

} // namespace

AnthropicLlmClient::AnthropicLlmClient(std::shared_ptr<pal::IHttpClient> httpClient,
                                       std::shared_ptr<pal::ILogger> logger,
                                       std::chrono::milliseconds retryBackoff)
    : httpClient_(std::move(httpClient)),
      logger_(std::move(logger)),
      retryBackoff_(retryBackoff) {}

Result<std::string> AnthropicLlmClient::normalizeMessagesEndpoint(std::string_view rawBaseUrl) {
    std::string url = domain::CardTextPolicy::trimAsciiWhitespace(rawBaseUrl);
    while (!url.empty() && url.back() == '/') {
        url.pop_back();
    }

    // Security policy: Credentialed LLM endpoints MUST strictly use https://
    if (!startsWithIgnoreCase(url, "https://") || url.size() <= 8U || url[8] == '/') {
        return fail(ErrorCode::InvalidArgument,
                    "AnthropicLlmClient",
                    "Credentialed LLM Base URL must use https://");
    }

    if (endsWith(url, "/v1/messages")) {
        return url;
    }
    if (endsWith(url, "/v1")) {
        return url + "/messages";
    }
    return url + "/v1/messages";
}

Result<pal::HttpResponse> AnthropicLlmClient::postMessagesJson(
    const domain::LlmConfig& cfg,
    const std::string& requestBodyJson,
    int transferTimeoutMs,
    const CancelToken& cancelToken) {
    if (cancelToken.isCancelled()) {
        return fail(ErrorCode::Cancelled, "AnthropicLlmClient", "LLM call cancelled");
    }

    const std::string apiKey = domain::CardTextPolicy::trimAsciiWhitespace(cfg.apiKey);
    if (apiKey.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "AnthropicLlmClient",
                    "Anthropic API key must not be empty");
    }

    auto endpointRes = normalizeMessagesEndpoint(cfg.baseUrl);
    if (!endpointRes) {
        return Unexpected(endpointRes.error());
    }

    pal::HttpRequest req;
    req.method = "POST";
    req.url = *endpointRes;
    req.headers["x-api-key"] = apiKey;
    req.headers["anthropic-version"] = "2023-06-01";
    req.headers["content-type"] = "application/json";
    req.body = requestBodyJson;
    req.connectTimeoutMs = 8000;
    req.transferTimeoutMs = transferTimeoutMs;
    // Security policy: NEVER follow redirects on requests carrying x-api-key!
    req.followRedirects = false;
    req.maxRedirects = 0;

    for (int attempt = 0; attempt < 2; ++attempt) {
        auto respRes = httpClient_->execute(req, cancelToken);
        if (!respRes) {
            return Unexpected(respRes.error());
        }

        const int status = respRes->statusCode;
        if (status >= 200 && status < 300) {
            return respRes;
        }

        if (status == 401 || status == 403) {
            return fail(ErrorCode::LlmAuthFailed,
                        "AnthropicLlmClient",
                        extractRemoteErrorMessage(respRes->body, status),
                        status);
        }

        const bool isRateLimit = (status == 429);
        const bool isTransientServer =
            (status == 500 || status == 502 || status == 503 || status == 529);

        if ((isRateLimit || isTransientServer) && attempt == 0) {
            if (!sleepCancellable(retryBackoff_, cancelToken)) {
                return fail(ErrorCode::Cancelled,
                            "AnthropicLlmClient",
                            "Cancelled during retry backoff");
            }
            continue;
        }

        if (isRateLimit) {
            return fail(ErrorCode::LlmRateLimited,
                        "AnthropicLlmClient",
                        extractRemoteErrorMessage(respRes->body, status),
                        status);
        }

        if (status >= 300 && status < 400) {
            return fail(ErrorCode::HttpStatusError,
                        "AnthropicLlmClient",
                        "Refused HTTP " + std::to_string(status) +
                            " redirect on credentialed LLM endpoint",
                        status);
        }

        return fail(ErrorCode::HttpStatusError,
                    "AnthropicLlmClient",
                    extractRemoteErrorMessage(respRes->body, status),
                    status);
    }

    return fail(ErrorCode::HttpStatusError, "AnthropicLlmClient", "Exhausted LLM request attempts");
}

Result<domain::ConnectionTestReport> AnthropicLlmClient::testConnection(
    const domain::LlmConfig& cfg, const CancelToken& cancelToken) {
    const std::string model =
        domain::CardTextPolicy::trimAsciiWhitespace(cfg.model).empty()
            ? "claude-sonnet-4-6"
            : domain::CardTextPolicy::trimAsciiWhitespace(cfg.model);

    nlohmann::json payload = {
        {"model", model},
        {"max_tokens", 8},
        {"messages", nlohmann::json::array({{{"role", "user"}, {"content", "ping"}}})}
    };

    auto respRes = postMessagesJson(cfg, payload.dump(), 15000, cancelToken);
    if (!respRes) {
        if (respRes.error().code == ErrorCode::Cancelled ||
            respRes.error().code == ErrorCode::InvalidArgument) {
            return Unexpected(respRes.error());
        }
        return domain::ConnectionTestReport{false, 0, respRes.error().message};
    }

    return domain::ConnectionTestReport{
        true, respRes->elapsedMs, "Anthropic Messages 接口连通正常"};
}

Result<std::vector<domain::SearchTopicPlan>> AnthropicLlmClient::planTopics(
    const domain::LlmConfig& cfg,
    const std::string& promptTemplate,
    const std::vector<domain::TopicFingerprint>& excludedFingerprints,
    const CancelToken& cancelToken) {
    const std::string model =
        domain::CardTextPolicy::trimAsciiWhitespace(cfg.model).empty()
            ? "claude-sonnet-4-6"
            : domain::CardTextPolicy::trimAsciiWhitespace(cfg.model);

    nlohmann::json toolSchema = {
        {"name", "emit_search_plan"},
        {"description", "输出 3~4 个互不重叠的 C++/Linux 中高难度技术检索主题计划"},
        {"input_schema",
         {{"type", "object"},
          {"required", nlohmann::json::array({"topics"})},
          {"properties",
           {{"topics",
             {{"type", "array"},
              {"minItems", 3},
              {"maxItems", 4},
              {"items",
               {{"type", "object"},
                {"required",
                 nlohmann::json::array({"domain", "focusSummary", "searchQueries"})},
                {"properties",
                 {{"domain", {{"type", "string"}}},
                  {"focusSummary", {{"type", "string"}}},
                  {"searchQueries",
                   {{"type", "array"},
                    {"minItems", 1},
                    {"maxItems", 2},
                    {"items", {{"type", "string"}}}}}}}}}}}}}}}};

    const std::string userMsg =
        "请根据系统提示词规划 4 个互不重叠的 C++ / Linux 深水区检索主题（其中第 4 个作为备选），"
        "严禁与以下【已学与在途主题清单】重复：\n" +
        formatExcludedFingerprints(excludedFingerprints);

    nlohmann::json reqBody = {
        {"model", model},
        {"max_tokens", 1024},
        {"system", promptTemplate},
        {"tools", nlohmann::json::array({toolSchema})},
        {"tool_choice", {{"type", "tool"}, {"name", "emit_search_plan"}}},
        {"messages", nlohmann::json::array({{{"role", "user"}, {"content", userMsg}}})}
    };

    auto respRes = postMessagesJson(cfg, reqBody.dump(), 45000, cancelToken);
    if (!respRes) {
        return Unexpected(respRes.error());
    }

    const nlohmann::json root = nlohmann::json::parse(respRes->body, nullptr, false);
    if (root.is_discarded()) {
        return fail(ErrorCode::LlmProtocolError,
                    "AnthropicLlmClient",
                    "Invalid JSON in Anthropic planTopics response");
    }

    const nlohmann::json* inputObj = findToolUseInput(root, "emit_search_plan");
    if (inputObj == nullptr || !inputObj->contains("topics") ||
        !(*inputObj)["topics"].is_array()) {
        return fail(ErrorCode::LlmProtocolError,
                    "AnthropicLlmClient",
                    "Missing emit_search_plan tool_use block");
    }

    std::vector<domain::SearchTopicPlan> plans;
    for (const auto& t : (*inputObj)["topics"]) {
        if (!t.is_object() || !t.contains("domain") || !t["domain"].is_string() ||
            !t.contains("focusSummary") || !t["focusSummary"].is_string() ||
            !t.contains("searchQueries") || !t["searchQueries"].is_array()) {
            return fail(ErrorCode::LlmProtocolError,
                        "AnthropicLlmClient",
                        "Malformed topic entry in emit_search_plan");
        }
        domain::SearchTopicPlan plan;
        plan.domain = domain::CardTextPolicy::trimAsciiWhitespace(t["domain"].get<std::string>());
        plan.focusSummary =
            domain::CardTextPolicy::trimAsciiWhitespace(t["focusSummary"].get<std::string>());
        for (const auto& q : t["searchQueries"]) {
            if (q.is_string()) {
                const auto qs = domain::CardTextPolicy::trimAsciiWhitespace(q.get<std::string>());
                if (!qs.empty()) {
                    plan.searchQueries.push_back(qs);
                }
            }
        }
        if (plan.domain.empty() || plan.focusSummary.empty() || plan.searchQueries.empty()) {
            return fail(ErrorCode::LlmProtocolError,
                        "AnthropicLlmClient",
                        "Empty required field in emit_search_plan");
        }
        plans.push_back(std::move(plan));
    }

    if (plans.size() < 3U) {
        return fail(ErrorCode::LlmProtocolError,
                    "AnthropicLlmClient",
                    "emit_search_plan must contain at least 3 topics");
    }
    return plans;
}

Result<std::vector<domain::CardGroup>> AnthropicLlmClient::synthesizeGroups(
    const domain::LlmConfig& cfg,
    const std::string& promptTemplate,
    const std::vector<ports::TopicEvidenceBundle>& evidenceBundles,
    const std::vector<domain::TopicFingerprint>& excludedFingerprints,
    const CancelToken& cancelToken) {
    if (evidenceBundles.size() != 3U) {
        return fail(ErrorCode::InvalidArgument,
                    "AnthropicLlmClient",
                    "synthesizeGroups requires exactly 3 TopicEvidenceBundles");
    }

    const std::string model =
        domain::CardTextPolicy::trimAsciiWhitespace(cfg.model).empty()
            ? "claude-sonnet-4-6"
            : domain::CardTextPolicy::trimAsciiWhitespace(cfg.model);

    nlohmann::json toolSchema = {
        {"name", "emit_curated_card_groups"},
        {"description", "基于 3 组权威网页证据一一对应输出 3 组×3 张 ≤200 字递进知识卡片"},
        {"input_schema",
         {{"type", "object"},
          {"required", nlohmann::json::array({"groups"})},
          {"properties",
           {{"groups",
             {{"type", "array"},
              {"minItems", 3},
              {"maxItems", 3},
              {"items",
               {{"type", "object"},
                {"required", nlohmann::json::array({"groupId", "domain", "cards"})},
                {"properties",
                 {{"groupId", {{"type", "string"}}},
                  {"domain", {{"type", "string"}}},
                  {"cards",
                   {{"type", "array"},
                    {"minItems", 3},
                    {"maxItems", 3},
                    {"items",
                     {{"type", "object"},
                      {"required",
                       nlohmann::json::array(
                           {"id", "stepIndex", "title", "body", "topicKey", "sourceUrl"})},
                      {"properties",
                       {{"id", {{"type", "string"}}},
                        {"stepIndex", {{"type", "integer"}, {"minimum", 1}, {"maximum", 3}}},
                        {"title", {{"type", "string"}}},
                        {"body", {{"type", "string"}}},
                        {"topicKey", {{"type", "string"}}},
                        {"sourceUrl", {{"type", "string"}}}}}}}}}}}}}}}}}}}};

    std::ostringstream userMsg;
    userMsg << "请严格依据下方按组绑定的权威网页证据生成 3 组×3 张递进卡片。\n"
            << "硬性要求：\n"
            << "1. 第 i 组输出必须对应【证据组 i】，且该组每张卡的 `sourceUrl` 必须原样取自该证据组列出的 URL 白名单。\n"
            << "2. 标题控制在 55 字符以内（硬上限 60 码点）；正文剥离格式符后严格控制在 130~195 字（硬上限 200 码点，下限 50 码点）。\n"
            << "3. 严禁与【已学与在途主题清单】重复：\n"
            << formatExcludedFingerprints(excludedFingerprints) << "\n";

    for (std::size_t i = 0; i < evidenceBundles.size(); ++i) {
        const auto& b = evidenceBundles[i];
        userMsg << "\n=== 【证据组 " << (i + 1U) << "】 " << b.topic.domain << " | "
                << b.topic.focusSummary << " ===\n";
        for (const auto& doc : b.documents) {
            userMsg << "允许引用的 sourceUrl: " << doc.url << "\n"
                    << "网页标题: " << doc.title << "\n"
                    << "提取正文:\n"
                    << doc.content << "\n---\n";
        }
    }

    nlohmann::json reqBody = {
        {"model", model},
        {"max_tokens", 4096},
        {"system", promptTemplate},
        {"tools", nlohmann::json::array({toolSchema})},
        {"tool_choice", {{"type", "tool"}, {"name", "emit_curated_card_groups"}}},
        {"messages",
         nlohmann::json::array({{{"role", "user"}, {"content", userMsg.str()}}})}
    };

    auto respRes = postMessagesJson(cfg, reqBody.dump(), 60000, cancelToken);
    if (!respRes) {
        return Unexpected(respRes.error());
    }

    const nlohmann::json root = nlohmann::json::parse(respRes->body, nullptr, false);
    if (root.is_discarded()) {
        return fail(ErrorCode::LlmProtocolError,
                    "AnthropicLlmClient",
                    "Invalid JSON in Anthropic synthesizeGroups response");
    }

    const nlohmann::json* inputObj = findToolUseInput(root, "emit_curated_card_groups");
    if (inputObj == nullptr || !inputObj->contains("groups") ||
        !(*inputObj)["groups"].is_array()) {
        return fail(ErrorCode::LlmProtocolError,
                    "AnthropicLlmClient",
                    "Missing emit_curated_card_groups tool_use block");
    }

    std::vector<domain::CardGroup> outGroups;
    for (const auto& gNode : (*inputObj)["groups"]) {
        if (!gNode.is_object() || !gNode.contains("groupId") || !gNode["groupId"].is_string() ||
            !gNode.contains("domain") || !gNode["domain"].is_string() ||
            !gNode.contains("cards") || !gNode["cards"].is_array()) {
            return fail(ErrorCode::LlmProtocolError,
                        "AnthropicLlmClient",
                        "Malformed group object in emit_curated_card_groups");
        }

        domain::CardGroup grp;
        grp.groupId = gNode["groupId"].get<std::string>();
        grp.domain = gNode["domain"].get<std::string>();

        for (const auto& cNode : gNode["cards"]) {
            if (!cNode.is_object() || !cNode.contains("id") || !cNode["id"].is_string() ||
                !cNode.contains("stepIndex") || !cNode["stepIndex"].is_number_integer() ||
                !cNode.contains("title") || !cNode["title"].is_string() ||
                !cNode.contains("body") || !cNode["body"].is_string() ||
                !cNode.contains("topicKey") || !cNode["topicKey"].is_string() ||
                !cNode.contains("sourceUrl") || !cNode["sourceUrl"].is_string()) {
                return fail(ErrorCode::LlmProtocolError,
                            "AnthropicLlmClient",
                            "Malformed card object in emit_curated_card_groups");
            }

            domain::Card card;
            card.id = cNode["id"].get<std::string>();
            card.groupId = grp.groupId;
            card.domain = grp.domain;
            card.stepIndex = cNode["stepIndex"].get<int>();
            card.stepTotal = cNode.value("stepTotal", 3);
            card.title = cNode["title"].get<std::string>();
            card.body = cNode["body"].get<std::string>();
            card.topicKey = cNode["topicKey"].get<std::string>();
            card.sourceUrl = cNode["sourceUrl"].get<std::string>();
            grp.cards.push_back(std::move(card));
        }

        outGroups.push_back(std::move(grp));
    }

    return outGroups;
}

} // namespace dailycard::gateway
