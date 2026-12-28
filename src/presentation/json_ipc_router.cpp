#include "presentation/json_ipc_router.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include "presentation/view_model_serializer.hpp"
#include "presentation/view_model_serializer_internal.hpp"
#include <nlohmann/json.hpp>
#include <utility>

namespace dailycard::presentation {

namespace {

std::string makeOkResponse(const std::string& id, const nlohmann::json& data) {
    return nlohmann::json{
        {"id", id},
        {"ok", true},
        {"data", data},
        {"error", nullptr}
    }.dump();
}

std::string makeErrorResponse(const std::string& id, ErrorCode code, const std::string& message) {
    return nlohmann::json{
        {"id", id},
        {"ok", false},
        {"error", {{"code", errorCodeName(code)}, {"message", message}}}
    }.dump();
}

std::string makeResultShellResponse(const std::string& id, const Result<ShellViewState>& res) {
    if (!res) {
        return makeErrorResponse(id, res.error().code, res.error().message);
    }
    return makeOkResponse(id, toJsonShellSnapshot(*res));
}

Result<std::string> requireNonEmptyStringParam(const nlohmann::json& params, const char* key) {
    if (!params.contains(key) || !params[key].is_string()) {
        return fail(ErrorCode::InvalidArgument,
                    "JsonIpcRouter",
                    std::string("Missing or non-string parameter: ") + key);
    }
    const auto val =
        domain::CardTextPolicy::trimAsciiWhitespace(params[key].get<std::string>());
    if (val.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "JsonIpcRouter",
                    std::string("Parameter must not be empty: ") + key);
    }
    return val;
}

} // namespace

JsonIpcRouter::JsonIpcRouter(
    IShellController& shellController,
    std::shared_ptr<domain::IDailyCardService> dailyCardService,
    std::shared_ptr<domain::ISettingsService> settingsService,
    std::shared_ptr<domain::IPromptService> promptService,
    std::shared_ptr<domain::IHistoryService> historyService,
    std::shared_ptr<pal::ITaskScheduler> scheduler,
    std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
    CancelToken appCancelToken,
    SessionActiveCheck sessionActiveCheck)
    : shellController_(shellController),
      dailyCardService_(std::move(dailyCardService)),
      settingsService_(std::move(settingsService)),
      promptService_(std::move(promptService)),
      historyService_(std::move(historyService)),
      scheduler_(std::move(scheduler)),
      mainDispatcher_(std::move(mainDispatcher)),
      appCancelToken_(std::move(appCancelToken)),
      sessionActiveCheck_(std::move(sessionActiveCheck)) {}

void JsonIpcRouter::handleRpc(const std::string& rawRequestJson,
                              std::shared_ptr<const SurfaceRpcSession> session,
                              pal::IWebViewHost::AsyncReplyFn reply) {
    if (!reply) {
        return;
    }
    if (session != nullptr && !session->alive.load(std::memory_order_acquire)) {
        return;
    }

    const nlohmann::json env = nlohmann::json::parse(rawRequestJson, nullptr, false);
    if (env.is_discarded() || !env.is_object()) {
        reply(makeErrorResponse("", ErrorCode::InvalidArgument, "Malformed JSON request"));
        return;
    }

    const std::string reqId =
        (env.contains("id") && env["id"].is_string()) ? env["id"].get<std::string>() : "";
    if (reqId.empty() || !env.contains("method") || !env["method"].is_string() ||
        !env.contains("params") || !env["params"].is_object()) {
        reply(makeErrorResponse(
            reqId, ErrorCode::InvalidArgument, "Invalid RPC envelope fields (id/method/params)"));
        return;
    }

    const std::string method = env["method"].get<std::string>();
    const nlohmann::json& params = env["params"];

    // 1. Shell surface commands
    if (method == "shell.getSnapshot") {
        reply(makeResultShellResponse(reqId, shellController_.getShellState()));
        return;
    }
    if (method == "shell.toggleCard") {
        reply(makeResultShellResponse(reqId, shellController_.toggleCardVisible()));
        return;
    }
    if (method == "shell.hideCard") {
        reply(makeResultShellResponse(reqId, shellController_.setCardVisible(false)));
        return;
    }
    if (method == "shell.minimizeToTray") {
        reply(makeResultShellResponse(reqId, shellController_.setMinimizedToTray(true)));
        return;
    }
    if (method == "shell.restoreFromTray") {
        std::optional<bool> openCard;
        if (params.contains("openCard")) {
            if (!params["openCard"].is_boolean()) {
                reply(makeErrorResponse(
                    reqId, ErrorCode::InvalidArgument, "params.openCard must be boolean"));
                return;
            }
            openCard = params["openCard"].get<bool>();
        }
        reply(makeResultShellResponse(reqId, shellController_.setMinimizedToTray(false, openCard)));
        return;
    }
    if (method == "shell.beginPillDrag") {
        for (const auto key : {"x", "y"}) {
            if (!params.contains(key) || !params[key].is_number_integer() ||
                params[key] < 0 || params[key] > 32767) {
                reply(makeErrorResponse(reqId, ErrorCode::InvalidArgument, "Invalid drag origin"));
                return;
            }
        }
        const bool captured = shellController_.beginPillDrag(params["x"].get<int>(), params["y"].get<int>());
        reply(makeOkResponse(reqId, nlohmann::json{{"captured", captured}}));
        return;
    }
    if (method == "shell.movePillBy") {
        if (!params.contains("dx") || !params["dx"].is_number_integer() ||
            !params.contains("dy") || !params["dy"].is_number_integer()) {
            reply(makeErrorResponse(
                reqId, ErrorCode::InvalidArgument, "params.dx and params.dy must be integers"));
            return;
        }
        shellController_.movePillBy(params["dx"].get<int>(), params["dy"].get<int>());
        reply(makeOkResponse(reqId, nlohmann::json{{"ok", true}}));
        return;
    }
    if (method == "shell.openSettings") {
        domain::SettingsTab tab = domain::SettingsTab::Config;
        if (params.contains("tab") && !params["tab"].is_null()) {
            if (!params["tab"].is_string()) {
                reply(makeErrorResponse(
                    reqId, ErrorCode::InvalidArgument, "params.tab must be string"));
                return;
            }
            auto tabRes = ViewModelSerializer::parseSettingsTab(params["tab"].get<std::string>());
            if (!tabRes) {
                reply(makeErrorResponse(reqId, tabRes.error().code, tabRes.error().message));
                return;
            }
            tab = *tabRes;
        }
        auto openRes = shellController_.openSettingsSurface(tab);
        if (!openRes) {
            reply(makeErrorResponse(reqId, openRes.error().code, openRes.error().message));
            return;
        }
        reply(makeOkResponse(reqId, nlohmann::json{{"ok", true}}));
        return;
    }

    // 2. Card interaction commands
    if (method == "card.markKnown") {
        auto cardIdRes = requireNonEmptyStringParam(params, "cardId");
        if (!cardIdRes) {
            reply(makeErrorResponse(reqId, cardIdRes.error().code, cardIdRes.error().message));
            return;
        }
        auto domRes = dailyCardService_->markCardKnown(*cardIdRes);
        if (!domRes) {
            reply(makeErrorResponse(reqId, domRes.error().code, domRes.error().message));
            return;
        }
        reply(makeResultShellResponse(reqId, shellController_.applyDomainUpdate(*domRes)));
        return;
    }
    if (method == "card.nextWithCheckIn") {
        auto cardIdRes = requireNonEmptyStringParam(params, "cardId");
        if (!cardIdRes) {
            reply(makeErrorResponse(reqId, cardIdRes.error().code, cardIdRes.error().message));
            return;
        }
        auto domRes = dailyCardService_->consumeCardWithCheckIn(*cardIdRes);
        if (!domRes) {
            reply(makeErrorResponse(reqId, domRes.error().code, domRes.error().message));
            return;
        }
        reply(makeResultShellResponse(reqId, shellController_.applyDomainUpdate(*domRes)));
        return;
    }
    if (method == "card.checkInAndClose") {
        auto cardIdRes = requireNonEmptyStringParam(params, "cardId");
        if (!cardIdRes) {
            reply(makeErrorResponse(reqId, cardIdRes.error().code, cardIdRes.error().message));
            return;
        }
        auto domRes = dailyCardService_->consumeCardWithCheckIn(*cardIdRes);
        if (!domRes) {
            reply(makeErrorResponse(reqId, domRes.error().code, domRes.error().message));
            return;
        }
        reply(makeResultShellResponse(reqId, shellController_.applyDomainUpdate(*domRes, false)));
        return;
    }
    if (method == "buffer.triggerReplenish") {
        auto domRes = dailyCardService_->triggerReplenish();
        if (!domRes) {
            reply(makeErrorResponse(reqId, domRes.error().code, domRes.error().message));
            return;
        }
        reply(makeResultShellResponse(reqId, shellController_.applyDomainUpdate(*domRes)));
        return;
    }

    // 3. Settings & asynchronous connection test
    if (method == "settings.get") {
        auto res = settingsService_->getSettings();
        if (!res) {
            reply(makeErrorResponse(reqId, res.error().code, res.error().message));
            return;
        }
        reply(makeOkResponse(reqId, toJsonAppSettings(*res)));
        return;
    }
    if (method == "settings.save") {
        auto parsedRes = fromJsonAppSettings(params);
        if (!parsedRes) {
            reply(makeErrorResponse(reqId, parsedRes.error().code, parsedRes.error().message));
            return;
        }
        auto savedRes = settingsService_->saveSettings(*parsedRes);
        if (!savedRes) {
            reply(makeErrorResponse(reqId, savedRes.error().code, savedRes.error().message));
            return;
        }
        // Synchronize ShellCoordinator immediately with the updated domain snapshot!
        if (auto domSnap = dailyCardService_->getSnapshot()) {
            (void)shellController_.applyDomainUpdate(*domSnap);
        }
        reply(makeOkResponse(reqId, toJsonAppSettings(*savedRes)));
        return;
    }
    if (method == "settings.testConnection") {
        if (!params.contains("baseUrl") || !params["baseUrl"].is_string() ||
            !params.contains("apiKey") || !params["apiKey"].is_string() ||
            !params.contains("model") || !params["model"].is_string()) {
            reply(makeErrorResponse(reqId,
                                    ErrorCode::InvalidArgument,
                                    "baseUrl, apiKey, and model must be strings"));
            return;
        }

        domain::LlmConfig probeCfg;
        probeCfg.baseUrl = params["baseUrl"].get<std::string>();
        probeCfg.apiKey = params["apiKey"].get<std::string>();
        probeCfg.model = params["model"].get<std::string>();

        const CancelToken combinedToken =
            (session != nullptr)
                ? CancelToken::combine(appCancelToken_, session->cancelSource.token())
                : appCancelToken_;

        auto settingsSvc = settingsService_;
        auto mainDisp = mainDispatcher_;
        auto activeCheck = sessionActiveCheck_;

        scheduler_->postBackground(
            [reqId,
             probeCfg = std::move(probeCfg),
             combinedToken,
             session,
             settingsSvc,
             mainDisp,
             activeCheck,
             reply = std::move(reply)]() mutable {
                auto probeRes = settingsSvc->testConnection(probeCfg, combinedToken);
                if (combinedToken.isCancelled() ||
                    (session != nullptr && !session->alive.load(std::memory_order_acquire))) {
                    return;
                }

                std::string respJson;
                if (!probeRes) {
                    if (probeRes.error().code == ErrorCode::Cancelled) {
                        return;
                    }
                    respJson =
                        makeErrorResponse(reqId, probeRes.error().code, probeRes.error().message);
                } else {
                    respJson = makeOkResponse(reqId, toJsonConnectionReport(*probeRes));
                }

                mainDisp->postToMain([session = std::move(session),
                                      activeCheck = std::move(activeCheck),
                                      reply = std::move(reply),
                                      respJson = std::move(respJson)]() {
                    if (session != nullptr) {
                        if (!session->alive.load(std::memory_order_acquire)) {
                            return;
                        }
                        if (activeCheck && !activeCheck(session.get())) {
                            return;
                        }
                    }
                    reply(respJson);
                });
            });
        return;
    }

    // 4. Prompt template catalog management
    if (method == "prompt.getCatalog") {
        auto res = promptService_->getCatalog();
        if (!res) {
            reply(makeErrorResponse(reqId, res.error().code, res.error().message));
            return;
        }
        reply(makeOkResponse(reqId, toJsonPromptCatalog(*res)));
        return;
    }
    if (method == "prompt.select") {
        auto idRes = requireNonEmptyStringParam(params, "id");
        if (!idRes) {
            reply(makeErrorResponse(reqId, idRes.error().code, idRes.error().message));
            return;
        }
        auto res = promptService_->selectTemplate(*idRes);
        if (!res) {
            reply(makeErrorResponse(reqId, res.error().code, res.error().message));
            return;
        }
        reply(makeOkResponse(reqId, toJsonPromptCatalog(*res)));
        return;
    }
    if (method == "prompt.create") {
        if (!params.contains("name") || !params["name"].is_string() ||
            !params.contains("content") || !params["content"].is_string()) {
            reply(makeErrorResponse(
                reqId, ErrorCode::InvalidArgument, "params.name and params.content must be strings"));
            return;
        }
        bool setActive = true;
        if (params.contains("setActive") && !params["setActive"].is_null()) {
            if (!params["setActive"].is_boolean()) {
                reply(makeErrorResponse(
                    reqId, ErrorCode::InvalidArgument, "params.setActive must be boolean"));
                return;
            }
            setActive = params["setActive"].get<bool>();
        }
        auto res = promptService_->createTemplate(
            params["name"].get<std::string>(),
            params["content"].get<std::string>(),
            setActive);
        if (!res) {
            reply(makeErrorResponse(reqId, res.error().code, res.error().message));
            return;
        }
        reply(makeOkResponse(reqId, toJsonPromptCatalog(*res)));
        return;
    }
    if (method == "prompt.update") {
        auto idRes = requireNonEmptyStringParam(params, "id");
        if (!idRes) {
            reply(makeErrorResponse(reqId, idRes.error().code, idRes.error().message));
            return;
        }
        if (!params.contains("name") || !params["name"].is_string() ||
            !params.contains("content") || !params["content"].is_string()) {
            reply(makeErrorResponse(
                reqId, ErrorCode::InvalidArgument, "params.name and params.content must be strings"));
            return;
        }
        auto res = promptService_->updateTemplate(
            *idRes,
            params["name"].get<std::string>(),
            params["content"].get<std::string>());
        if (!res) {
            reply(makeErrorResponse(reqId, res.error().code, res.error().message));
            return;
        }
        reply(makeOkResponse(reqId, toJsonPromptCatalog(*res)));
        return;
    }
    if (method == "prompt.delete") {
        auto idRes = requireNonEmptyStringParam(params, "id");
        if (!idRes) {
            reply(makeErrorResponse(reqId, idRes.error().code, idRes.error().message));
            return;
        }
        auto res = promptService_->deleteTemplate(*idRes);
        if (!res) {
            reply(makeErrorResponse(reqId, res.error().code, res.error().message));
            return;
        }
        reply(makeOkResponse(reqId, toJsonPromptCatalog(*res)));
        return;
    }

    // 5. History & footprint
    if (method == "history.list") {
        domain::HistoryFilter filter;
        if (params.contains("query") && params["query"].is_string()) {
            filter.keyword = params["query"].get<std::string>();
        }
        if (params.contains("domain") && params["domain"].is_string()) {
            filter.domain = params["domain"].get<std::string>();
        }
        if (params.contains("reason") && !params["reason"].is_null()) {
            if (!params["reason"].is_string()) {
                reply(makeErrorResponse(
                    reqId, ErrorCode::InvalidArgument, "params.reason must be string"));
                return;
            }
            const std::string rStr = params["reason"].get<std::string>();
            if (!rStr.empty() && rStr != "all") {
                auto rRes = ViewModelSerializer::parseConsumeReason(rStr);
                if (!rRes) {
                    reply(makeErrorResponse(reqId, rRes.error().code, rRes.error().message));
                    return;
                }
                filter.reason = *rRes;
            }
        }
        auto listRes = historyService_->listHistory(filter);
        if (!listRes) {
            reply(makeErrorResponse(reqId, listRes.error().code, listRes.error().message));
            return;
        }
        reply(makeOkResponse(reqId, toJsonHistoryList(*listRes)));
        return;
    }
    if (method == "history.restoreCard") {
        auto cardIdRes = requireNonEmptyStringParam(params, "cardId");
        if (!cardIdRes) {
            reply(makeErrorResponse(reqId, cardIdRes.error().code, cardIdRes.error().message));
            return;
        }
        auto domRes = historyService_->restoreCard(*cardIdRes);
        if (!domRes) {
            reply(makeErrorResponse(reqId, domRes.error().code, domRes.error().message));
            return;
        }
        reply(makeResultShellResponse(reqId, shellController_.applyDomainUpdate(*domRes)));
        return;
    }

    reply(makeErrorResponse(
        reqId, ErrorCode::InvalidArgument, "Unknown or unsupported RPC method: " + method));
}

} // namespace dailycard::presentation
