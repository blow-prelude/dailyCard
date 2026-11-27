#pragma once

#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <cctype>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace dailycard::domain {

struct CardTextPolicy {
    static constexpr std::size_t kMinTitleCodePoints = 1;
    static constexpr std::size_t kMaxTitleCodePoints = 60;
    static constexpr std::size_t kMinBodyCodePoints = 50;
    static constexpr std::size_t kMaxBodyCodePoints = 200;

    static std::string trimAsciiWhitespace(std::string_view sv) {
        std::size_t start = 0;
        while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])) != 0) {
            ++start;
        }
        std::size_t end = sv.size();
        while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1])) != 0) {
            --end;
        }
        return std::string(sv.substr(start, end - start));
    }

    static std::string stripInlineMarkers(std::string_view sv) {
        std::string out;
        out.reserve(sv.size());
        std::size_t i = 0;
        while (i < sv.size()) {
            if (sv[i] == '`') {
                ++i;
                continue;
            }
            if (i + 1 < sv.size() && sv[i] == '*' && sv[i + 1] == '*') {
                i += 2;
                continue;
            }
            out.push_back(sv[i]);
            ++i;
        }
        return out;
    }

    // Returns std::nullopt if the byte sequence contains invalid UTF-8.
    static std::optional<std::size_t> countUtf8CodePoints(std::string_view sv) noexcept {
        std::size_t count = 0;
        std::size_t i = 0;
        const auto n = sv.size();
        while (i < n) {
            const auto b0 = static_cast<unsigned char>(sv[i]);
            std::size_t seqLen = 0;
            unsigned int cp = 0;
            if ((b0 & 0x80U) == 0U) {
                seqLen = 1;
                cp = b0;
            } else if ((b0 & 0xE0U) == 0xC0U) {
                seqLen = 2;
                cp = b0 & 0x1FU;
            } else if ((b0 & 0xF0U) == 0xE0U) {
                seqLen = 3;
                cp = b0 & 0x0FU;
            } else if ((b0 & 0xF8U) == 0xF0U) {
                seqLen = 4;
                cp = b0 & 0x07U;
            } else {
                return std::nullopt;
            }

            if (i + seqLen > n) {
                return std::nullopt;
            }
            for (std::size_t k = 1; k < seqLen; ++k) {
                const auto bk = static_cast<unsigned char>(sv[i + k]);
                if ((bk & 0xC0U) != 0x80U) {
                    return std::nullopt;
                }
                cp = (cp << 6U) | (bk & 0x3FU);
            }

            // Reject overlong encodings, UTF-16 surrogates, and out-of-range code points.
            if ((seqLen == 2 && cp < 0x80U) ||
                (seqLen == 3 && (cp < 0x800U || (cp >= 0xD800U && cp <= 0xDFFFU))) ||
                (seqLen == 4 && (cp < 0x10000U || cp > 0x10FFFFU))) {
                return std::nullopt;
            }

            i += seqLen;
            ++count;
        }
        return count;
    }

    static std::optional<std::size_t> measureVisibleCodePoints(std::string_view text) {
        const std::string stripped = trimAsciiWhitespace(stripInlineMarkers(text));
        return countUtf8CodePoints(stripped);
    }

    static std::string normalizeFingerprintKey(std::string_view raw) {
        std::string out;
        out.reserve(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) {
            const auto ch = static_cast<unsigned char>(raw[i]);
            if (ch < 0x80U) {
                if (std::isalnum(ch) != 0) {
                    out.push_back(static_cast<char>(std::tolower(ch)));
                } else if (ch == '.' || ch == '_' || ch == '-' || ch == ':') {
                    if (out.empty() || out.back() != '.') {
                        out.push_back('.');
                    }
                }
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
        while (!out.empty() && out.back() == '.') {
            out.pop_back();
        }
        return out;
    }

    static Result<std::size_t> validateTitleAndBody(std::string_view title,
                                                    std::string_view body,
                                                    ErrorCode errCode,
                                                    const char* component) {
        const auto titleTrimmed = trimAsciiWhitespace(title);
        if (titleTrimmed.empty()) {
            return fail(errCode, component, "Card title must not be empty");
        }
        const auto titleLen = measureVisibleCodePoints(titleTrimmed);
        if (!titleLen.has_value()) {
            return fail(errCode, component, "Card title contains invalid UTF-8");
        }
        if (*titleLen < kMinTitleCodePoints || *titleLen > kMaxTitleCodePoints) {
            return fail(errCode,
                        component,
                        "Card title length out of bounds [1, 60]: " + std::to_string(*titleLen));
        }

        const auto bodyTrimmed = trimAsciiWhitespace(body);
        if (bodyTrimmed.empty()) {
            return fail(errCode, component, "Card body must not be empty");
        }
        const auto bodyLen = measureVisibleCodePoints(bodyTrimmed);
        if (!bodyLen.has_value()) {
            return fail(errCode, component, "Card body contains invalid UTF-8");
        }
        if (*bodyLen < kMinBodyCodePoints || *bodyLen > kMaxBodyCodePoints) {
            return fail(errCode,
                        component,
                        "Card body visible length out of bounds [50, 200]: " +
                            std::to_string(*bodyLen));
        }
        return *bodyLen;
    }
};

} // namespace dailycard::domain
