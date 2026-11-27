#include "gateway/anthropic_llm_client.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include <cctype>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <optional>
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

// Compatible with native Anthropic tool_use, reasoning models (thinking + tool_use),
// stringified tool_use.input adapters, and text-block JSON fallback.
std::optional<nlohmann::json> extractStructuredToolPayload(const nlohmann::json& respRoot,
                                                           std::string_view expectedToolName) {
    if (!respRoot.is_object() || !respRoot.contains("content") ||
        !respRoot["content"].is_array()) {
        return std::nullopt;
    }

    // Pass 1: Look for exact tool_use block (skipping any preceding thinking blocks)
    for (const auto& block : respRoot["content"]) {
        if (!block.is_object()) {
            continue;
        }
        if (block.value("type", std::string{}) == "tool_use" &&
            block.value("name", std::string{}) == expectedToolName &&
            block.contains("input")) {
            if (block["input"].is_object()) {
                return std::optional<nlohmann::json>(std::in_place, block["input"]);
            }
            if (block["input"].is_string()) {
                auto parsed = nlohmann::json::parse(
                    block["input"].get<std::string>(), nullptr, false);
                if (!parsed.is_discarded() && parsed.is_object()) {
                    return std::optional<nlohmann::json>(std::in_place, std::move(parsed));
                }
            }
        }
    }

    // Pass 2: Fallback if an Anthropic-compatible gateway emitted JSON inside a text block
    for (const auto& block : respRoot["content"]) {
        if (!block.is_object() || block.value("type", std::string{}) != "text" ||
            !block.contains("text") || !block["text"].is_string()) {
            continue;
        }
        const std::string txt = block["text"].get<std::string>();
        const auto firstBrace = txt.find('{');
        const auto lastBrace = txt.rfind('}');
        if (firstBrace != std::string::npos && lastBrace != std::string::npos &&
            lastBrace > firstBrace) {
            auto parsed = nlohmann::json::parse(
                txt.substr(firstBrace, lastBrace - firstBrace + 1U), nullptr, false);
            if (!parsed.is_discarded() && parsed.is_object()) {
                return std::optional<nlohmann::json>(std::in_place, std::move(parsed));
            }
        }
    }

    return std::nullopt;
}

std::string summarizeResponseDiagnostics(const nlohmann::json& respRoot) {
    if (!respRoot.is_object()) {
        return "non-object response";
    }
    const std::string stopReason = respRoot.value("stop_reason", std::string{"unknown"});
    int inTok = 0;
    int outTok = 0;
    if (respRoot.contains("usage") && respRoot["usage"].is_object()) {
        inTok = respRoot["usage"].value("input_tokens", 0);
        outTok = respRoot["usage"].value("output_tokens", 0);
    }
    std::string blockTypes;
    if (respRoot.contains("content") && respRoot["content"].is_array()) {
        for (const auto& b : respRoot["content"]) {
            if (b.is_object()) {
                if (!blockTypes.empty()) blockTypes += ",";
                blockTypes += b.value("type", std::string{"?"});
            }
        }
    }
    return "stop_reason=" + stopReason + ", usage=" + std::to_string(inTok) + "->" +
           std::to_string(outTok) + ", blocks=[" + blockTypes + "]";
}

std::optional<int> parseStepIndexField(const nlohmann::json& cNode) {
    if (!cNode.contains("stepIndex")) {
        return std::nullopt;
    }
    if (cNode["stepIndex"].is_number_integer()) {
        return cNode["stepIndex"].get<int>();
    }
    if (cNode["stepIndex"].is_string()) {
        const auto s = cNode["stepIndex"].get<std::string>();
        if (!s.empty() && std::isdigit(static_cast<unsigned char>(s[0])) != 0) {
            return std::atoi(s.c_str());
        }
    }
    return std::nullopt;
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
    req.connectTimeoutMs = 10000;
    req.transferTimeoutMs = transferTimeoutMs;
    // Security policy: NEVER follow redirects on requests carrying x-api-key!
    req.followRedirects = false;
    req.maxRedirects = 0;

    for (int attempt = 0; attempt < 2; ++attempt) {
        auto respRes = httpClient_->execute(req, cancelToken);
        if (!respRes) {
            if (logger_ != nullptr) {
                logger_->log(pal::LogLevel::Warn,
                             "AnthropicLlmClient",
                             "Transport error calling " + req.url + ": " +
                                 respRes.error().message);
            }
            return Unexpected(respRes.error());
        }

        const int status = respRes->statusCode;
        if (status >= 200 && status < 300) {
            return respRes;
        }

        // Compatibility fallback: if a strict non-thinking gateway rejects the `thinking` field with HTTP 400,
        // strip `thinking` from JSON body and immediately retry once.
        if (status == 400 && attempt == 0 && respRes->body.find("thinking") != std::string::npos) {
            auto retryJson = nlohmann::json::parse(req.body, nullptr, false);
            if (!retryJson.is_discarded() && retryJson.is_object() &&
                retryJson.contains("thinking")) {
                retryJson.erase("thinking");
                req.body = retryJson.dump();
                continue;
            }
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
            if (logger_ != nullptr) {
                logger_->log(pal::LogLevel::Warn,
                             "AnthropicLlmClient",
                             "Transient HTTP " + std::to_string(status) +
                                 " from LLM endpoint, retrying once...");
            }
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
        {"max_tokens", 32},
        {"messages", nlohmann::json::array({{{"role", "user"}, {"content", "ping"}}})}
    };

    auto respRes = postMessagesJson(cfg, payload.dump(), 20000, cancelToken);
    if (!respRes) {
        if (respRes.error().code == ErrorCode::Cancelled ||
            respRes.error().code == ErrorCode::InvalidArgument) {
            return Unexpected(respRes.error());
        }
        return domain::ConnectionTestReport{false, 0, respRes.error().message};
    }

    if (logger_ != nullptr) {
        logger_->log(pal::LogLevel::Info,
                     "AnthropicLlmClient",
                     "Connection probe succeeded for model='" + model + "' in " +
                         std::to_string(respRes->elapsedMs) + "ms");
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
        {"description", "根据系统提示词要求，输出 3~4 个互不重叠的技术检索主题计划"},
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
        "请严格遵循系统提示词（System Prompt）设定的技术领域、目标读者水平与选题深度准则，规划 4 个互不重叠的技术检索主题（其中第 4 个作为备选），"
        "每个主题给出 1~2 条精炼的 2~4 词搜索短语（例如 \"cppreference unique_ptr\"、\"man7 epoll\"、\"linux tcp close_wait\"，切勿写超过 5 个词的长句！），"
        "严禁与以下【已学与在途主题清单】重复，直接调用 emit_search_plan 工具输出：\n" +
        formatExcludedFingerprints(excludedFingerprints);

    nlohmann::json reqBody = {
        {"model", model},
        {"max_tokens", 4096},
        {"thinking", {{"type", "disabled"}}},
        {"system", promptTemplate},
        {"tools", nlohmann::json::array({toolSchema})},
        {"tool_choice", {{"type", "tool"}, {"name", "emit_search_plan"}}},
        {"messages", nlohmann::json::array({{{"role", "user"}, {"content", userMsg}}})}
    };

    if (logger_ != nullptr) {
        logger_->log(pal::LogLevel::Info,
                     "AnthropicLlmClient",
                     "Calling planTopics (model=" + model + ", max_tokens=4096, excluded=" +
                         std::to_string(excludedFingerprints.size()) + ")");
    }

    auto respRes = postMessagesJson(cfg, reqBody.dump(), 90000, cancelToken);
    if (!respRes) {
        return Unexpected(respRes.error());
    }

    const nlohmann::json root = nlohmann::json::parse(respRes->body, nullptr, false);
    if (root.is_discarded()) {
        return fail(ErrorCode::LlmProtocolError,
                    "AnthropicLlmClient",
                    "Invalid JSON in Anthropic planTopics response");
    }

    const std::string diag = summarizeResponseDiagnostics(root);
    if (logger_ != nullptr) {
        logger_->log(pal::LogLevel::Info,
                     "AnthropicLlmClient",
                     "planTopics completed in " + std::to_string(respRes->elapsedMs) +
                         "ms (" + diag + ")");
    }

    const auto inputObj = extractStructuredToolPayload(root, "emit_search_plan");
    if (!inputObj.has_value() || !inputObj->contains("topics") ||
        !(*inputObj)["topics"].is_array()) {
        return fail(ErrorCode::LlmProtocolError,
                    "AnthropicLlmClient",
                    "Missing emit_search_plan tool_use block (" + diag + ")");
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
                        {"title",
                         {{"type", "string"},
                          {"description", "具体追问式标题，总字符数 <= 45（英文按单字母计）"}}},
                        {"body",
                         {{"type", "string"},
                          {"description",
                           "2~3 句高密度机制干货，总字符数（每个英文字母均算 1 字符！）严格控制在 90~140 字符之间，严禁超过 170 字符"}}},
                        {"topicKey", {{"type", "string"}}},
                        {"sourceUrl", {{"type", "string"}}}}}}}}}}}}}}}}}}}};

    std::ostringstream userMsg;
    userMsg << "请严格依据下方按组绑定的权威网页证据生成 3 组×3 张递进卡片，并调用 emit_curated_card_groups 输出。\n"
            << "硬性校验规则（违背任意一条整批将入库失败）：\n"
            << "1. 第 i 组输出必须对应【证据组 i】，且该组每张卡的 `sourceUrl` 必须与该证据组给出的 URL 完全逐字符一致。\n"
            << "2. 系统按 UTF-8 码点硬性统计长度（注意：每个英文字母、下划线、冒号、空格均单独计为 1 个字符！例如 `std::memory_order_acquire` 独占 25 个字符！）：\n"
            << "   - `title`：精炼追问句式，总长度控制在 15~45 个字符（硬上限 60 字符）；\n"
            << "   - `body`：仅写 2~3 句最核心因果与机制，中文汉字控制在 **80~115 字以内**，使加上英文符号后的总字符数稳定落在 **100~155 字符**（硬上限 200 字符，宁短勿长！）。\n"
            << "3. 严禁与【已学与在途主题清单】重复，9 张卡的 `id`、`topicKey`、`title` 必须互不相同：\n"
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
        {"thinking", {{"type", "disabled"}}},
        {"system", promptTemplate},
        {"tools", nlohmann::json::array({toolSchema})},
        {"tool_choice", {{"type", "tool"}, {"name", "emit_curated_card_groups"}}},
        {"messages",
         nlohmann::json::array({{{"role", "user"}, {"content", userMsg.str()}}})}
    };

    if (logger_ != nullptr) {
        logger_->log(pal::LogLevel::Info,
                     "AnthropicLlmClient",
                     "Calling synthesizeGroups (model=" + model + ", max_tokens=8192)");
    }

    auto respRes = postMessagesJson(cfg, reqBody.dump(), 120000, cancelToken);
    if (!respRes) {
        return Unexpected(respRes.error());
    }

    const nlohmann::json root = nlohmann::json::parse(respRes->body, nullptr, false);
    if (root.is_discarded()) {
        return fail(ErrorCode::LlmProtocolError,
                    "AnthropicLlmClient",
                    "Invalid JSON in Anthropic synthesizeGroups response");
    }

    const std::string diag = summarizeResponseDiagnostics(root);
    if (logger_ != nullptr) {
        logger_->log(pal::LogLevel::Info,
                     "AnthropicLlmClient",
                     "synthesizeGroups completed in " + std::to_string(respRes->elapsedMs) +
                         "ms (" + diag + ")");
    }

    const auto inputObj = extractStructuredToolPayload(root, "emit_curated_card_groups");
    if (!inputObj.has_value() || !inputObj->contains("groups") ||
        !(*inputObj)["groups"].is_array()) {
        return fail(ErrorCode::LlmProtocolError,
                    "AnthropicLlmClient",
                    "Missing emit_curated_card_groups tool_use block (" + diag + ")");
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
            const auto stepIdxOpt = cNode.is_object() ? parseStepIndexField(cNode) : std::nullopt;
            if (!cNode.is_object() || !cNode.contains("id") || !cNode["id"].is_string() ||
                !stepIdxOpt.has_value() ||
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
            card.stepIndex = *stepIdxOpt;
            card.stepTotal = 3;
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
