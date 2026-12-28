#include "gateway/composite_web_search_engine.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <lexbor/dom/dom.h>
#include <lexbor/html/html.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>

namespace dailycard::gateway {

namespace {

struct LexborDocDeleter {
    void operator()(lxb_html_document_t* doc) const noexcept {
        if (doc != nullptr) {
            lxb_html_document_destroy(doc);
        }
    }
};
using UniqueLexborDoc = std::unique_ptr<lxb_html_document_t, LexborDocDeleter>;

struct LexborCollectionDeleter {
    void operator()(lxb_dom_collection_t* col) const noexcept {
        if (col != nullptr) {
            lxb_dom_collection_destroy(col, true);
        }
    }
};
using UniqueLexborCollection = std::unique_ptr<lxb_dom_collection_t, LexborCollectionDeleter>;

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (std::size_t i = 0; i < sv.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i])));
    }
    return out;
}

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

std::string urlEncode(std::string_view input) {
    std::string out;
    out.reserve(input.size() * 3U);
    for (unsigned char c : input) {
        if (std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            char buf[8]{};
            std::snprintf(buf, sizeof(buf), "%%%02X", static_cast<unsigned int>(c));
            out.append(buf);
        }
    }
    return out;
}

int hexVal(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string urlDecode(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '+') {
            out.push_back(' ');
        } else if (input[i] == '%' && i + 2U < input.size()) {
            const int hi = hexVal(input[i + 1U]);
            const int lo = hexVal(input[i + 2U]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2U;
                continue;
            }
            out.push_back(input[i]);
        } else {
            out.push_back(input[i]);
        }
    }
    return out;
}

int base64UrlVal(char c) noexcept {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return -1;
}

std::string base64UrlDecode(std::string_view in) {
    std::string out;
    out.reserve((in.size() * 3U) / 4U);
    unsigned int val = 0;
    int bits = -8;
    for (char ch : in) {
        if (ch == '=') {
            break;
        }
        const int v = base64UrlVal(ch);
        if (v < 0) {
            continue;
        }
        val = (val << 6U) | static_cast<unsigned int>(v);
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((val >> static_cast<unsigned int>(bits)) & 0xFFU));
            bits -= 8;
        }
    }
    return out;
}

std::string extractHostLower(std::string_view url) {
    std::size_t pos = 0;
    if (startsWithIgnoreCase(url, "https://")) {
        pos = 8U;
    } else if (startsWithIgnoreCase(url, "http://")) {
        pos = 7U;
    } else {
        return {};
    }
    std::size_t end = url.find_first_of("/:?#", pos);
    if (end == std::string_view::npos) {
        end = url.size();
    }
    return toLowerAscii(url.substr(pos, end - pos));
}

bool hostMatchesDomain(std::string_view host, std::string_view domain) noexcept {
    if (host == domain) {
        return true;
    }
    if (host.size() > domain.size() + 1U &&
        host.substr(host.size() - domain.size()) == domain &&
        host[host.size() - domain.size() - 1U] == '.') {
        return true;
    }
    return false;
}

std::string extractPathLower(std::string_view url) {
    std::size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos) {
        return {};
    }
    std::size_t pathStart = url.find('/', schemeEnd + 3U);
    if (pathStart == std::string_view::npos) {
        return "/";
    }
    std::size_t pathEnd = url.find_first_of("?#", pathStart);
    return toLowerAscii(url.substr(pathStart, pathEnd - pathStart));
}

std::string collapseInlineWhitespace(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    bool inSpace = false;
    for (unsigned char c : sv) {
        if (std::isspace(c) != 0) {
            if (!out.empty()) {
                inSpace = true;
            }
        } else {
            if (inSpace) {
                out.push_back(' ');
                inSpace = false;
            }
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string nodeTextTrimmed(lxb_dom_node_t* node) {
    if (node == nullptr) {
        return {};
    }
    std::size_t len = 0;
    const lxb_char_t* raw = lxb_dom_node_text_content(node, &len);
    if (raw == nullptr || len == 0U) {
        return {};
    }
    return collapseInlineWhitespace(
        std::string_view(reinterpret_cast<const char*>(raw), len));
}

// Bing can return an entire first page about "linux" or "cppreference" alone.
// Prefer the concrete symbol in a short technical query.
std::string searchTerm(const std::string& query) {
    std::istringstream words(query);
    std::string first;
    const bool cppIndex = startsWithIgnoreCase(query, "cppreference ") ||
                          startsWithIgnoreCase(query, "std::");
    for (std::string word; words >> word;) {
        const auto lower = toLowerAscii(word);
        if (lower == "cppreference" || lower == "man7" || lower == "linux" ||
            lower == "c++" || lower == "cpp") continue;
        if (word.rfind("std::", 0) == 0) word.erase(0, 5);
        // The standard library index lists the owning type, not its members.
        if (const auto end = word.find_first_of(":<("); end != std::string::npos) {
            word.resize(end);
        }
        if (word.empty()) continue;
        if (cppIndex || word.find('_') != std::string::npos) return word;
        // For phrases such as "close 返回值 EBADF fd 泄漏 lsof 排查", use the
        // accompanying tool or API instead of a common English verb.
        if ((first == "close" || first == "open" || first == "read" || first == "write") &&
            word.size() >= 4 && word != "stdio" &&
            word.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos) {
            return word;
        }
        if (first.empty()) first = word;
    }
    return first.empty() ? query : first;
}

Result<std::vector<ports::WebSearchHit>> lookupCppSymbol(
    pal::IHttpClient& http, const std::string& symbol, const CancelToken& cancelToken) {
    pal::HttpRequest req;
    req.url = "https://cppreference.cn/cpp/symbol_index";
    req.transferTimeoutMs = 15000;
    auto page = http.execute(req, cancelToken);
    if (!page) return Unexpected(page.error());
    std::vector<ports::WebSearchHit> hits;
    if (page->statusCode != 200) return hits;
    UniqueLexborDoc doc(lxb_html_document_create());
    if (!doc || lxb_html_document_parse(doc.get(),
            reinterpret_cast<const lxb_char_t*>(page->body.data()), page->body.size()) != LXB_STATUS_OK) {
        return fail(ErrorCode::ExtractionFailed, "CompositeWebSearchEngine", "Invalid C++ symbol index");
    }
    const auto body = lxb_html_document_body_element(doc.get());
    UniqueLexborCollection links(lxb_dom_collection_make(&doc->dom_document, 64));
    if (!body || !links) return hits;
    lxb_dom_elements_by_tag_name(lxb_dom_interface_element(body), links.get(),
                                 reinterpret_cast<const lxb_char_t*>("a"), 1U);
    for (std::size_t i = 0; i < lxb_dom_collection_length(links.get()); ++i) {
        auto anchor = lxb_dom_collection_element(links.get(), i);
        const auto label = nodeTextTrimmed(lxb_dom_interface_node(anchor));
        if (label != symbol && label != symbol + "<>()" && label != symbol + "()") continue;
        std::size_t len = 0;
        const auto href = lxb_dom_element_get_attribute(
            anchor, reinterpret_cast<const lxb_char_t*>("href"), 4U, &len);
        if (!href) continue;
        const std::string path(reinterpret_cast<const char*>(href), len);
        if (path.rfind("/cpp/", 0) == 0 && path.find("..") == std::string::npos) {
            hits.push_back({"std::" + symbol, "https://cppreference.cn" + path, {}, 0});
        }
    }
    return hits;
}

} // namespace

CompositeWebSearchEngine::CompositeWebSearchEngine(
    std::shared_ptr<pal::IHttpClient> httpClient,
    std::shared_ptr<pal::ILogger> logger)
    : httpClient_(std::move(httpClient)), logger_(std::move(logger)) {}

void CompositeWebSearchEngine::logInfo(std::string_view msg) const noexcept {
    if (logger_ != nullptr) {
        logger_->log(pal::LogLevel::Info, "CompositeWebSearchEngine", msg);
    }
}

void CompositeWebSearchEngine::logWarn(std::string_view msg) const noexcept {
    if (logger_ != nullptr) {
        logger_->log(pal::LogLevel::Warn, "CompositeWebSearchEngine", msg);
    }
}

int CompositeWebSearchEngine::scoreDomainAuthority(std::string_view url) {
    const std::string host = extractHostLower(url);
    if (host.empty()) {
        return 0;
    }

    static constexpr std::string_view kTier1Domains[] = {
        "cppreference.com",
        "cppreference.cn",
        "man7.org",
        "docs.kernel.org",
        "kernel.org",
        "lwn.net",
        "isocpp.org",
    };
    for (const auto d : kTier1Domains) {
        if (hostMatchesDomain(host, d)) {
            return 40;
        }
    }

    static constexpr std::string_view kTier2Domains[] = {
        "gcc.gnu.org",
        "llvm.org",
        "gnu.org",
        "abseil.io",
        "boost.org",
        "github.com",
        "github.io",
    };
    for (const auto d : kTier2Domains) {
        if (hostMatchesDomain(host, d)) {
            return 20;
        }
    }

    return 0;
}

bool CompositeWebSearchEngine::isBlacklistedUrl(std::string_view url) {
    const std::string host = extractHostLower(url);
    if (host.empty()) {
        return true;
    }

    static constexpr std::string_view kBlockedDomains[] = {
        "youtube.com",
        "youtu.be",
        "bilibili.com",
        "tiktok.com",
        "zhihu.com",
        "csdn.net",
        "quora.com",
        "pinterest.com",
        "baike.baidu.com",
        "dictionary.cambridge.org",
        "iciba.com",
        "koolearn.com",
        "dictionary.net",
        "dict.cn",
        "deepl.com",
        "collinsdictionary.com",
        "learn-en.org",
        "duckduckgo.com",
        "bing.com",
        "microsoft.com",
    };
    for (const auto d : kBlockedDomains) {
        if (hostMatchesDomain(host, d)) {
            return true;
        }
    }

    const std::string path = extractPathLower(url);
    // Reject bare domain homepages (e.g. "https://en.cppreference.com/") which are index menus, not articles.
    if (path.empty() || path == "/") {
        return true;
    }
    if (path == "/main_page" || path == "/%e9%a6%96%e9%a1%b5" ||
        path == "/cpp/" || path == "/cpp/language") return true;
    const auto page = path.substr(path.rfind('/') + 1);
    if (page == "login" || page == "signin") return true;

    static constexpr std::string_view kBlockedExts[] = {
        ".pdf", ".zip", ".tar.gz", ".tgz", ".xz", ".7z", ".deb", ".rpm", ".exe", ".png", ".jpg"
    };
    for (const auto ext : kBlockedExts) {
        if (path.size() >= ext.size() &&
            path.compare(path.size() - ext.size(), ext.size(), ext) == 0) {
            return true;
        }
    }
    return false;
}

std::string CompositeWebSearchEngine::decodeDuckDuckGoTargetUrl(std::string_view rawHref) {
    std::string href = domain::CardTextPolicy::trimAsciiWhitespace(rawHref);
    if (href.empty()) {
        return {};
    }
    if (href.rfind("//", 0) == 0) {
        href = "https:" + href;
    }

    const auto qPos = href.find('?');
    if (qPos != std::string::npos) {
        const std::string_view queryPart = std::string_view(href).substr(qPos + 1U);
        std::size_t start = 0;
        while (start < queryPart.size()) {
            std::size_t amp = queryPart.find('&', start);
            if (amp == std::string_view::npos) {
                amp = queryPart.size();
            }
            const std::string_view kv = queryPart.substr(start, amp - start);
            if (kv.rfind("uddg=", 0) == 0) {
                return domain::CardTextPolicy::trimAsciiWhitespace(urlDecode(kv.substr(5U)));
            }
            start = amp + 1U;
        }
    }

    return href;
}

std::string CompositeWebSearchEngine::decodeBingTargetUrl(std::string_view rawHref) {
    std::string href = domain::CardTextPolicy::trimAsciiWhitespace(rawHref);
    if (href.empty()) {
        return {};
    }

    // Decode Bing click-wrapper URLs: https://www.bing.com/ck/a?...&u=a1<base64url>&...
    const auto host = extractHostLower(href);
    if (hostMatchesDomain(host, "bing.com")) {
        const auto qPos = href.find('?');
        if (qPos != std::string::npos) {
            const std::string_view queryPart = std::string_view(href).substr(qPos + 1U);
            std::size_t start = 0;
            while (start < queryPart.size()) {
                std::size_t amp = queryPart.find('&', start);
                if (amp == std::string_view::npos) {
                    amp = queryPart.size();
                }
                const std::string_view kv = queryPart.substr(start, amp - start);
                if (kv.rfind("u=a1", 0) == 0 && kv.size() > 4U) {
                    const std::string decoded = base64UrlDecode(kv.substr(4U));
                    if (startsWithIgnoreCase(decoded, "http://") ||
                        startsWithIgnoreCase(decoded, "https://")) {
                        return domain::CardTextPolicy::trimAsciiWhitespace(decoded);
                    }
                }
                start = amp + 1U;
            }
        }
    }

    return href;
}

Result<std::vector<ports::WebSearchHit>> CompositeWebSearchEngine::search(
    const std::string& query,
    const domain::SearchConfig& searchCfg,
    std::size_t maxHits,
    const CancelToken& cancelToken) {
    if (cancelToken.isCancelled()) {
        return fail(ErrorCode::Cancelled, "CompositeWebSearchEngine", "Search cancelled");
    }

    const std::string cleanQuery = domain::CardTextPolicy::trimAsciiWhitespace(query);
    if (cleanQuery.empty() || maxHits == 0U) {
        return fail(ErrorCode::InvalidArgument,
                    "CompositeWebSearchEngine",
                    "Search query must not be empty and maxHits must be > 0");
    }

    const std::string encodedQuery = urlEncode(cleanQuery);
    std::vector<ports::WebSearchHit> rawHits;
    std::string activeProvider;

    const std::string searxBase =
        domain::CardTextPolicy::trimAsciiWhitespace(searchCfg.searxngBaseUrl);
    if (!searxBase.empty()) {
        auto searxRes = searchViaSearxng(searxBase, encodedQuery, cancelToken);
        if (searxRes && !searxRes->empty()) {
            rawHits = std::move(*searxRes);
            activeProvider = "SearXNG";
        } else if (!searxRes && searxRes.error().code == ErrorCode::Cancelled) {
            return Unexpected(searxRes.error());
        } else {
            const std::string reason =
                searxRes ? "empty result set" : searxRes.error().message;
            logWarn("SearXNG channel unavailable (" + reason +
                    "), falling back to DuckDuckGo HTML");
        }
    }

    auto filterAndRank = [&](std::vector<ports::WebSearchHit> candidates) {
        std::set<std::string> seenUrls;
        std::vector<ports::WebSearchHit> out;
        out.reserve(candidates.size());
        for (auto& h : candidates) {
            h.url = domain::CardTextPolicy::trimAsciiWhitespace(h.url);
            if (h.url.empty() || isBlacklistedUrl(h.url)) {
                continue;
            }
            if (!seenUrls.insert(h.url).second) {
                continue;
            }
            h.authorityWeight = scoreDomainAuthority(h.url);
            out.push_back(std::move(h));
        }
        std::stable_sort(out.begin(),
                         out.end(),
                         [](const ports::WebSearchHit& a, const ports::WebSearchHit& b) {
                             return a.authorityWeight > b.authorityWeight;
                         });
        return out;
    };

    std::vector<ports::WebSearchHit> filtered;
    if (!rawHits.empty()) {
        filtered = filterAndRank(std::move(rawHits));
    }

    const auto term = searchTerm(cleanQuery);
    if (filtered.empty() && (startsWithIgnoreCase(cleanQuery, "cppreference ") ||
                             startsWithIgnoreCase(cleanQuery, "std::"))) {
        auto matches = lookupCppSymbol(*httpClient_, term, cancelToken);
        if (matches) {
            filtered = filterAndRank(std::move(*matches));
            activeProvider = "CppreferenceIndex";
        } else if (matches.error().code == ErrorCode::Cancelled) {
            return Unexpected(matches.error());
        } else {
            logWarn("C++ index unavailable: " + matches.error().message);
        }
    }

    // Channel 2: DuckDuckGo HTML (zero-key primary)
    if (filtered.empty()) {
        auto ddgRes = searchViaDuckDuckGoHtml(encodedQuery, cancelToken);
        if (ddgRes && !ddgRes->empty()) {
            filtered = filterAndRank(std::move(*ddgRes));
            if (!filtered.empty()) {
                activeProvider = "DuckDuckGoHTML";
            }
        } else if (!ddgRes) {
            if (ddgRes.error().code == ErrorCode::Cancelled) {
                return Unexpected(ddgRes.error());
            }
            logWarn("DuckDuckGo HTML channel did not return usable results (" +
                    ddgRes.error().message + "), falling back to Bing HTML");
        }
    }

    // Channel 3: Bing HTML fallback (resilient when shared TUN/proxy exit IP gets DDG HTTP 202)
    if (filtered.empty()) {
        const auto bingTerm = term.find('_') != std::string::npos || cleanQuery.find(term) != 0
                                  ? term : cleanQuery;
        auto bingRes = searchViaBingHtml(urlEncode(bingTerm), cancelToken);
        if (!bingRes) {
            if (bingRes.error().code == ErrorCode::Cancelled) {
                return Unexpected(bingRes.error());
            }
            logWarn("Bing HTML fallback failed for '" + cleanQuery +
                    "': " + bingRes.error().message);
        } else if (!bingRes->empty()) {
            const auto needle = toLowerAscii(term);
            bingRes->erase(std::remove_if(bingRes->begin(), bingRes->end(),
                [&](const ports::WebSearchHit& hit) {
                    return toLowerAscii(hit.title + " " + hit.snippet + " " + extractPathLower(hit.url))
                               .find(needle) == std::string::npos;
                }), bingRes->end());
            filtered = filterAndRank(std::move(*bingRes));
            if (!filtered.empty()) {
                activeProvider = "BingHTML";
            }
        }
    }

    if (filtered.empty()) {
        return fail(ErrorCode::SearchEmptyResult,
                    "CompositeWebSearchEngine",
                    "No usable authoritative web search hits for query: " + cleanQuery);
    }

    if (filtered.size() > maxHits) {
        filtered.resize(maxHits);
    }

    logInfo("Search '" + cleanQuery + "' via " + activeProvider + " -> " +
            std::to_string(filtered.size()) + " hits (top: " + filtered.front().url +
            ", weight=" + std::to_string(filtered.front().authorityWeight) + ")");
    return filtered;
}

Result<std::vector<ports::WebSearchHit>> CompositeWebSearchEngine::searchViaSearxng(
    const std::string& baseUrl,
    const std::string& encodedQuery,
    const CancelToken& cancelToken) {
    if (!startsWithIgnoreCase(baseUrl, "http://") &&
        !startsWithIgnoreCase(baseUrl, "https://")) {
        return fail(ErrorCode::InvalidArgument,
                    "CompositeWebSearchEngine",
                    "SearXNG base URL must start with http:// or https://");
    }

    std::string base = baseUrl;
    while (!base.empty() && base.back() == '/') {
        base.pop_back();
    }

    pal::HttpRequest req;
    req.method = "GET";
    req.url = base + "/search?q=" + encodedQuery + "&format=json&language=auto";
    req.headers["Accept"] = "application/json";
    req.connectTimeoutMs = 6000;
    req.transferTimeoutMs = 15000;
    req.followRedirects = true;
    req.maxRedirects = 3;

    auto respRes = httpClient_->execute(req, cancelToken);
    if (!respRes) {
        return Unexpected(respRes.error());
    }
    if (respRes->statusCode != 200) {
        return fail(ErrorCode::HttpStatusError,
                    "CompositeWebSearchEngine",
                    "SearXNG returned HTTP " + std::to_string(respRes->statusCode),
                    respRes->statusCode);
    }

    const nlohmann::json root = nlohmann::json::parse(respRes->body, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("results") ||
        !root["results"].is_array()) {
        return fail(ErrorCode::ExtractionFailed,
                    "CompositeWebSearchEngine",
                    "Malformed SearXNG JSON payload");
    }

    std::vector<ports::WebSearchHit> out;
    for (const auto& item : root["results"]) {
        if (!item.is_object()) {
            continue;
        }
        ports::WebSearchHit hit;
        hit.url = item.value("url", std::string{});
        hit.title = collapseInlineWhitespace(item.value("title", std::string{}));
        hit.snippet = collapseInlineWhitespace(item.value("content", std::string{}));
        if (!hit.url.empty() && !hit.title.empty()) {
            out.push_back(std::move(hit));
        }
    }
    return out;
}

Result<std::vector<ports::WebSearchHit>> CompositeWebSearchEngine::searchViaDuckDuckGoHtml(
    const std::string& encodedQuery,
    const CancelToken& cancelToken) {
    pal::HttpRequest req;
    req.method = "GET";
    req.url = "https://html.duckduckgo.com/html/?q=" + encodedQuery;
    req.headers["Accept"] = "text/html,application/xhtml+xml";
    req.headers["Accept-Language"] = "en-US,en;q=0.9";
    req.connectTimeoutMs = 8000;
    req.transferTimeoutMs = 15000;
    req.followRedirects = true;
    req.maxRedirects = 3;

    auto respRes = httpClient_->execute(req, cancelToken);
    if (!respRes) {
        return Unexpected(respRes.error());
    }
    // Note: HTTP 202 on html.duckduckgo.com indicates anti-bot challenge on shared proxy exit IP!
    if (respRes->statusCode != 200) {
        return fail(ErrorCode::HttpStatusError,
                    "CompositeWebSearchEngine",
                    "DuckDuckGo HTML returned HTTP " + std::to_string(respRes->statusCode) +
                        (respRes->statusCode == 202
                             ? " (shared proxy/TUN exit IP challenged by DuckDuckGo)"
                             : ""),
                    respRes->statusCode);
    }

    UniqueLexborDoc doc(lxb_html_document_create());
    if (!doc) {
        return fail(ErrorCode::ExtractionFailed,
                    "CompositeWebSearchEngine",
                    "Failed allocating lexbor HTML document");
    }

    const lxb_status_t st = lxb_html_document_parse(
        doc.get(),
        reinterpret_cast<const lxb_char_t*>(respRes->body.data()),
        respRes->body.size());
    if (st != LXB_STATUS_OK) {
        return fail(ErrorCode::ExtractionFailed,
                    "CompositeWebSearchEngine",
                    "Failed parsing DuckDuckGo HTML response");
    }

    lxb_html_body_element_t* bodyEl = lxb_html_document_body_element(doc.get());
    if (bodyEl == nullptr) {
        return std::vector<ports::WebSearchHit>{};
    }

    UniqueLexborCollection resultsCol(lxb_dom_collection_make(&doc->dom_document, 32));
    if (!resultsCol) {
        return fail(ErrorCode::ExtractionFailed,
                    "CompositeWebSearchEngine",
                    "Failed allocating DOM collection");
    }

    lxb_dom_elements_by_class_name(lxb_dom_interface_element(bodyEl),
                                   resultsCol.get(),
                                   reinterpret_cast<const lxb_char_t*>("result"),
                                   6U);

    std::vector<ports::WebSearchHit> hits;
    for (std::size_t i = 0; i < lxb_dom_collection_length(resultsCol.get()); ++i) {
        lxb_dom_element_t* resEl = lxb_dom_collection_element(resultsCol.get(), i);
        if (resEl == nullptr) {
            continue;
        }

        UniqueLexborCollection linkCol(lxb_dom_collection_make(&doc->dom_document, 4));
        lxb_dom_elements_by_class_name(resEl,
                                       linkCol.get(),
                                       reinterpret_cast<const lxb_char_t*>("result__a"),
                                       9U);
        if (lxb_dom_collection_length(linkCol.get()) == 0U) {
            continue;
        }

        lxb_dom_element_t* anchor = lxb_dom_collection_element(linkCol.get(), 0);
        std::size_t hrefLen = 0;
        const lxb_char_t* rawHref = lxb_dom_element_get_attribute(
            anchor, reinterpret_cast<const lxb_char_t*>("href"), 4U, &hrefLen);
        if (rawHref == nullptr || hrefLen == 0U) {
            continue;
        }

        ports::WebSearchHit hit;
        hit.url = decodeDuckDuckGoTargetUrl(
            std::string_view(reinterpret_cast<const char*>(rawHref), hrefLen));
        hit.title = nodeTextTrimmed(lxb_dom_interface_node(anchor));

        UniqueLexborCollection snipCol(lxb_dom_collection_make(&doc->dom_document, 4));
        lxb_dom_elements_by_class_name(resEl,
                                       snipCol.get(),
                                       reinterpret_cast<const lxb_char_t*>("result__snippet"),
                                       15U);
        if (lxb_dom_collection_length(snipCol.get()) > 0U) {
            hit.snippet = nodeTextTrimmed(
                lxb_dom_interface_node(lxb_dom_collection_element(snipCol.get(), 0)));
        }

        if (!hit.url.empty() && !hit.title.empty()) {
            hits.push_back(std::move(hit));
        }
    }

    return hits;
}

Result<std::vector<ports::WebSearchHit>> CompositeWebSearchEngine::searchViaBingHtml(
    const std::string& encodedQuery,
    const CancelToken& cancelToken) {
    pal::HttpRequest req;
    req.method = "GET";
    req.url = "https://cn.bing.com/search?q=" + encodedQuery;
    req.headers["Accept"] = "text/html,application/xhtml+xml";
    req.headers["Accept-Language"] = "en-US,en;q=0.9,zh-CN;q=0.8";
    req.connectTimeoutMs = 8000;
    req.transferTimeoutMs = 15000;
    req.followRedirects = true;
    req.maxRedirects = 3;

    auto respRes = httpClient_->execute(req, cancelToken);
    if (!respRes) {
        return Unexpected(respRes.error());
    }
    if (respRes->statusCode != 200) {
        return fail(ErrorCode::HttpStatusError,
                    "CompositeWebSearchEngine",
                    "Bing HTML returned HTTP " + std::to_string(respRes->statusCode),
                    respRes->statusCode);
    }

    UniqueLexborDoc doc(lxb_html_document_create());
    if (!doc) {
        return fail(ErrorCode::ExtractionFailed,
                    "CompositeWebSearchEngine",
                    "Failed allocating lexbor HTML document");
    }

    const lxb_status_t st = lxb_html_document_parse(
        doc.get(),
        reinterpret_cast<const lxb_char_t*>(respRes->body.data()),
        respRes->body.size());
    if (st != LXB_STATUS_OK) {
        return fail(ErrorCode::ExtractionFailed,
                    "CompositeWebSearchEngine",
                    "Failed parsing Bing HTML response");
    }

    lxb_html_body_element_t* bodyEl = lxb_html_document_body_element(doc.get());
    if (bodyEl == nullptr) {
        return std::vector<ports::WebSearchHit>{};
    }

    UniqueLexborCollection algoCol(lxb_dom_collection_make(&doc->dom_document, 32));
    if (!algoCol) {
        return fail(ErrorCode::ExtractionFailed,
                    "CompositeWebSearchEngine",
                    "Failed allocating DOM collection");
    }

    lxb_dom_elements_by_class_name(lxb_dom_interface_element(bodyEl),
                                   algoCol.get(),
                                   reinterpret_cast<const lxb_char_t*>("b_algo"),
                                   6U);

    std::vector<ports::WebSearchHit> hits;
    for (std::size_t i = 0; i < lxb_dom_collection_length(algoCol.get()); ++i) {
        lxb_dom_element_t* itemEl = lxb_dom_collection_element(algoCol.get(), i);
        if (itemEl == nullptr) {
            continue;
        }

        UniqueLexborCollection h2Col(lxb_dom_collection_make(&doc->dom_document, 4));
        lxb_dom_elements_by_tag_name(
            itemEl, h2Col.get(), reinterpret_cast<const lxb_char_t*>("h2"), 2U);
        if (lxb_dom_collection_length(h2Col.get()) == 0U) {
            continue;
        }

        lxb_dom_element_t* h2El = lxb_dom_collection_element(h2Col.get(), 0);
        UniqueLexborCollection aCol(lxb_dom_collection_make(&doc->dom_document, 4));
        lxb_dom_elements_by_tag_name(
            h2El, aCol.get(), reinterpret_cast<const lxb_char_t*>("a"), 1U);
        if (lxb_dom_collection_length(aCol.get()) == 0U) {
            continue;
        }

        lxb_dom_element_t* anchor = lxb_dom_collection_element(aCol.get(), 0);
        std::size_t hrefLen = 0;
        const lxb_char_t* rawHref = lxb_dom_element_get_attribute(
            anchor, reinterpret_cast<const lxb_char_t*>("href"), 4U, &hrefLen);
        if (rawHref == nullptr || hrefLen == 0U) {
            continue;
        }

        ports::WebSearchHit hit;
        hit.url = decodeBingTargetUrl(
            std::string_view(reinterpret_cast<const char*>(rawHref), hrefLen));
        hit.title = nodeTextTrimmed(lxb_dom_interface_node(anchor));

        UniqueLexborCollection capCol(lxb_dom_collection_make(&doc->dom_document, 4));
        lxb_dom_elements_by_class_name(itemEl,
                                       capCol.get(),
                                       reinterpret_cast<const lxb_char_t*>("b_caption"),
                                       9U);
        if (lxb_dom_collection_length(capCol.get()) > 0U) {
            hit.snippet = nodeTextTrimmed(
                lxb_dom_interface_node(lxb_dom_collection_element(capCol.get(), 0)));
        }

        if (!hit.url.empty() && !hit.title.empty()) {
            hits.push_back(std::move(hit));
        }
    }

    return hits;
}

} // namespace dailycard::gateway
