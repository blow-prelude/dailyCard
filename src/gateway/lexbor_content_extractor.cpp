#include "gateway/lexbor_content_extractor.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include <algorithm>
#include <cctype>
#include <lexbor/dom/dom.h>
#include <lexbor/html/html.h>
#include <memory>
#include <string>
#include <vector>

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

std::string truncateUtf8ByCodePoints(std::string_view sv, std::size_t maxCodePoints) {
    std::size_t cpCount = 0;
    std::size_t i = 0;
    while (i < sv.size() && cpCount < maxCodePoints) {
        const auto b0 = static_cast<unsigned char>(sv[i]);
        std::size_t step = 1;
        if ((b0 & 0x80U) == 0U) {
            step = 1;
        } else if ((b0 & 0xE0U) == 0xC0U) {
            step = 2;
        } else if ((b0 & 0xF0U) == 0xE0U) {
            step = 3;
        } else if ((b0 & 0xF8U) == 0xF0U) {
            step = 4;
        }
        if (i + step > sv.size()) {
            break;
        }
        i += step;
        ++cpCount;
    }
    return std::string(sv.substr(0, i));
}

std::string normalizeDocumentWhitespace(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());

    bool prevWasSpace = false;
    int consecutiveNewlines = 0;

    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char ch = raw[i];
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            while (!out.empty() && out.back() == ' ') {
                out.pop_back();
            }
            if (!out.empty() && consecutiveNewlines < 2) {
                out.push_back('\n');
                ++consecutiveNewlines;
            }
            prevWasSpace = false;
        } else if (std::isspace(static_cast<unsigned char>(ch)) != 0) {
            if (!out.empty() && consecutiveNewlines == 0 && !prevWasSpace) {
                out.push_back(' ');
                prevWasSpace = true;
            }
        } else {
            out.push_back(ch);
            prevWasSpace = false;
            consecutiveNewlines = 0;
        }
    }

    return domain::CardTextPolicy::trimAsciiWhitespace(out);
}

void removeByTag(lxb_html_document_t* doc, lxb_dom_element_t* root, std::string_view tag) {
    UniqueLexborCollection col(lxb_dom_collection_make(&doc->dom_document, 16));
    if (!col) {
        return;
    }
    lxb_dom_elements_by_tag_name(
        root, col.get(), reinterpret_cast<const lxb_char_t*>(tag.data()), tag.size());
    std::vector<lxb_dom_node_t*> toRemove;
    toRemove.reserve(lxb_dom_collection_length(col.get()));
    for (std::size_t i = 0; i < lxb_dom_collection_length(col.get()); ++i) {
        toRemove.push_back(lxb_dom_collection_node(col.get(), i));
    }
    for (lxb_dom_node_t* n : toRemove) {
        if (n != nullptr && n->parent != nullptr) {
            lxb_dom_node_remove(n);
        }
    }
}

void removeByClass(lxb_html_document_t* doc, lxb_dom_element_t* root, std::string_view cls) {
    UniqueLexborCollection col(lxb_dom_collection_make(&doc->dom_document, 16));
    if (!col) {
        return;
    }
    lxb_dom_elements_by_class_name(
        root, col.get(), reinterpret_cast<const lxb_char_t*>(cls.data()), cls.size());
    std::vector<lxb_dom_node_t*> toRemove;
    toRemove.reserve(lxb_dom_collection_length(col.get()));
    for (std::size_t i = 0; i < lxb_dom_collection_length(col.get()); ++i) {
        toRemove.push_back(lxb_dom_collection_node(col.get(), i));
    }
    for (lxb_dom_node_t* n : toRemove) {
        if (n != nullptr && n->parent != nullptr) {
            lxb_dom_node_remove(n);
        }
    }
}

lxb_dom_element_t* findMainContainer(lxb_html_document_t* doc, lxb_dom_element_t* bodyEl) {
    // 1. #mw-content-text (cppreference)
    {
        UniqueLexborCollection col(lxb_dom_collection_make(&doc->dom_document, 4));
        lxb_dom_elements_by_attr(bodyEl,
                                 col.get(),
                                 reinterpret_cast<const lxb_char_t*>("id"),
                                 2U,
                                 reinterpret_cast<const lxb_char_t*>("mw-content-text"),
                                 15U,
                                 false);
        if (lxb_dom_collection_length(col.get()) > 0U) {
            return lxb_dom_collection_element(col.get(), 0);
        }
    }

    // 2. <article> -> <main>
    for (std::string_view tag : {"article", "main"}) {
        UniqueLexborCollection col(lxb_dom_collection_make(&doc->dom_document, 4));
        lxb_dom_elements_by_tag_name(
            bodyEl, col.get(), reinterpret_cast<const lxb_char_t*>(tag.data()), tag.size());
        if (lxb_dom_collection_length(col.get()) > 0U) {
            return lxb_dom_collection_element(col.get(), 0);
        }
    }

    // 3. .man-text (man7.org)
    {
        UniqueLexborCollection col(lxb_dom_collection_make(&doc->dom_document, 4));
        lxb_dom_elements_by_class_name(bodyEl,
                                       col.get(),
                                       reinterpret_cast<const lxb_char_t*>("man-text"),
                                       8U);
        if (lxb_dom_collection_length(col.get()) > 0U) {
            return lxb_dom_collection_element(col.get(), 0);
        }
    }

    return bodyEl;
}

std::string elementTagLower(lxb_dom_element_t* el) {
    std::size_t len = 0;
    const lxb_char_t* name = lxb_dom_element_local_name(el, &len);
    if (name == nullptr || len == 0U) {
        return {};
    }
    return toLowerAscii(std::string_view(reinterpret_cast<const char*>(name), len));
}

bool isBlockTag(std::string_view tag) noexcept {
    return tag == "p" || tag == "div" || tag == "section" || tag == "article" ||
           tag == "li" || tag == "pre" || tag == "h1" || tag == "h2" || tag == "h3" ||
           tag == "h4" || tag == "tr" || tag == "blockquote";
}

void serializeDomNode(lxb_dom_node_t* node, bool insidePre, std::string& out) {
    if (node == nullptr) {
        return;
    }

    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        std::size_t len = 0;
        const lxb_char_t* txt = lxb_dom_node_text_content(node, &len);
        if (txt != nullptr && len > 0U) {
            out.append(reinterpret_cast<const char*>(txt), len);
        }
        return;
    }

    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        for (lxb_dom_node_t* ch = lxb_dom_node_first_child(node); ch != nullptr;
             ch = lxb_dom_node_next(ch)) {
            serializeDomNode(ch, insidePre, out);
        }
        return;
    }

    lxb_dom_element_t* el = lxb_dom_interface_element(node);
    const std::string tag = elementTagLower(el);
    if (tag == "br") {
        out.push_back('\n');
        return;
    }

    if (!insidePre && (tag == "code" || tag == "tt")) {
        std::size_t len = 0;
        const lxb_char_t* rawTxt = lxb_dom_node_text_content(node, &len);
        if (rawTxt != nullptr && len > 0U) {
            const std::string trimmed = domain::CardTextPolicy::trimAsciiWhitespace(
                std::string_view(reinterpret_cast<const char*>(rawTxt), len));
            const auto cp = domain::CardTextPolicy::countUtf8CodePoints(trimmed);
            if (!trimmed.empty() && trimmed.find('\n') == std::string::npos &&
                cp.has_value() && *cp <= 60U) {
                out.push_back('`');
                out.append(trimmed);
                out.push_back('`');
                return;
            }
        }
    }

    const bool block = isBlockTag(tag);
    const bool nextPre = insidePre || (tag == "pre");
    if (block && !out.empty() && out.back() != '\n') {
        out.push_back('\n');
    }

    for (lxb_dom_node_t* ch = lxb_dom_node_first_child(node); ch != nullptr;
         ch = lxb_dom_node_next(ch)) {
        serializeDomNode(ch, nextPre, out);
    }

    if (block && !out.empty() && out.back() != '\n') {
        out.push_back('\n');
    }
}

} // namespace

LexborContentExtractor::LexborContentExtractor(std::shared_ptr<pal::IHttpClient> httpClient,
                                               std::shared_ptr<pal::ILogger> logger)
    : httpClient_(std::move(httpClient)), logger_(std::move(logger)) {}

Result<ports::CleanWebDocument> LexborContentExtractor::fetchAndExtract(
    const std::string& url,
    std::size_t maxChars,
    const CancelToken& cancelToken) {
    if (cancelToken.isCancelled()) {
        return fail(ErrorCode::Cancelled, "LexborContentExtractor", "Extraction cancelled");
    }

    const std::string cleanUrl = domain::CardTextPolicy::trimAsciiWhitespace(url);
    if ((!startsWithIgnoreCase(cleanUrl, "https://") &&
         !startsWithIgnoreCase(cleanUrl, "http://")) ||
        maxChars == 0U) {
        return fail(ErrorCode::InvalidArgument,
                    "LexborContentExtractor",
                    "Invalid URL or maxChars for extraction");
    }

    pal::HttpRequest req;
    req.method = "GET";
    req.url = cleanUrl;
    req.headers["Accept"] = "text/html,application/xhtml+xml,text/plain;q=0.9";
    req.connectTimeoutMs = 8000;
    req.transferTimeoutMs = 25000;
    req.followRedirects = true;
    req.maxRedirects = 5;

    auto respRes = httpClient_->execute(req, cancelToken);
    if (!respRes) {
        return Unexpected(respRes.error());
    }
    if (respRes->statusCode < 200 || respRes->statusCode >= 300) {
        return fail(ErrorCode::HttpStatusError,
                    "LexborContentExtractor",
                    "HTTP status " + std::to_string(respRes->statusCode) + " for " + cleanUrl,
                    respRes->statusCode);
    }

    std::string contentType;
    if (auto it = respRes->headers.find("content-type"); it != respRes->headers.end()) {
        contentType = toLowerAscii(it->second);
    }
    if (!contentType.empty() && contentType.find("text/html") == std::string::npos &&
        contentType.find("text/plain") == std::string::npos &&
        contentType.find("application/xhtml+xml") == std::string::npos) {
        return fail(ErrorCode::ExtractionFailed,
                    "LexborContentExtractor",
                    "Unsupported Content-Type: " + contentType);
    }

    std::string_view rawView(respRes->body);
    if (rawView.size() > kMaxRawHtmlBytes) {
        rawView = rawView.substr(0, kMaxRawHtmlBytes);
    }

    if (contentType.find("text/plain") != std::string::npos) {
        std::string normalized = normalizeDocumentWhitespace(rawView);
        normalized = truncateUtf8ByCodePoints(normalized, maxChars);
        const auto cp = domain::CardTextPolicy::countUtf8CodePoints(normalized);
        if (!cp.has_value() || *cp < kMinExtractedCodePoints) {
            return fail(ErrorCode::ExtractionFailed,
                        "LexborContentExtractor",
                        "Plain-text body too short after normalization");
        }
        return ports::CleanWebDocument{cleanUrl, cleanUrl, std::move(normalized)};
    }

    return extractFromHtml(cleanUrl, rawView, maxChars);
}

Result<ports::CleanWebDocument> LexborContentExtractor::extractFromHtml(
    const std::string& sourceUrl,
    std::string_view htmlBytes,
    std::size_t maxChars) {
    UniqueLexborDoc doc(lxb_html_document_create());
    if (!doc) {
        return fail(ErrorCode::ExtractionFailed,
                    "LexborContentExtractor",
                    "Failed creating lexbor HTML document");
    }

    const lxb_status_t st = lxb_html_document_parse(
        doc.get(),
        reinterpret_cast<const lxb_char_t*>(htmlBytes.data()),
        htmlBytes.size());
    if (st != LXB_STATUS_OK) {
        return fail(ErrorCode::ExtractionFailed,
                    "LexborContentExtractor",
                    "Failed parsing HTML document");
    }

    std::string pageTitle;
    {
        std::size_t titleLen = 0;
        const lxb_char_t* rawTitle = lxb_html_document_title(doc.get(), &titleLen);
        if (rawTitle != nullptr && titleLen > 0U) {
            pageTitle = normalizeDocumentWhitespace(
                std::string_view(reinterpret_cast<const char*>(rawTitle), titleLen));
        }
    }

    lxb_html_body_element_t* bodyNode = lxb_html_document_body_element(doc.get());
    if (bodyNode == nullptr) {
        return fail(ErrorCode::ExtractionFailed,
                    "LexborContentExtractor",
                    "HTML document contains no <body>");
    }

    lxb_dom_element_t* bodyEl = lxb_dom_interface_element(bodyNode);

    static constexpr std::string_view kNoiseTags[] = {
        "script", "style",  "noscript", "iframe", "svg",  "canvas",
        "nav",    "header", "footer",   "aside",  "form", "button"
    };
    for (const auto tag : kNoiseTags) {
        removeByTag(doc.get(), bodyEl, tag);
    }

    static constexpr std::string_view kNoiseClasses[] = {
        "sidebar", "navbar", "t-navbar", "toc", "breadcrumb", "advertisement", "cookie-banner"
    };
    for (const auto cls : kNoiseClasses) {
        removeByClass(doc.get(), bodyEl, cls);
    }

    lxb_dom_element_t* mainEl = findMainContainer(doc.get(), bodyEl);
    std::string serialized;
    serialized.reserve(std::min<std::size_t>(htmlBytes.size(), maxChars * 4U));
    serializeDomNode(lxb_dom_interface_node(mainEl), false, serialized);

    std::string cleanText = normalizeDocumentWhitespace(serialized);
    cleanText = truncateUtf8ByCodePoints(cleanText, maxChars);

    const auto cpCount = domain::CardTextPolicy::countUtf8CodePoints(cleanText);
    if (!cpCount.has_value() || *cpCount < kMinExtractedCodePoints) {
        return fail(ErrorCode::ExtractionFailed,
                    "LexborContentExtractor",
                    "Extracted readable body has fewer than 80 characters");
    }

    if (pageTitle.empty()) {
        pageTitle = sourceUrl;
    }
    return ports::CleanWebDocument{sourceUrl, std::move(pageTitle), std::move(cleanText)};
}

} // namespace dailycard::gateway
