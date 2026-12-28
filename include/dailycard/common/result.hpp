#pragma once

#include <cassert>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace dailycard {

enum class ErrorCode {
    Ok = 0,
    InvalidArgument,
    NotFound,
    Cancelled,

    StorageIoError,
    SchemaMigrationFailed,
    SeedDataCorrupted,

    NetworkUnreachable,
    ConnectionNotEstablished, // Transport failed before the HTTP request was sent.
    HttpStatusError,
    SearchEmptyResult,
    ExtractionFailed,
    LlmAuthFailed,
    LlmRateLimited,
    LlmProtocolError,
    ContentValidationFailed,

    PlatformError
};

inline const char* errorCodeName(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::Ok:
            return "Ok";
        case ErrorCode::InvalidArgument:
            return "InvalidArgument";
        case ErrorCode::NotFound:
            return "NotFound";
        case ErrorCode::Cancelled:
            return "Cancelled";
        case ErrorCode::StorageIoError:
            return "StorageIoError";
        case ErrorCode::SchemaMigrationFailed:
            return "SchemaMigrationFailed";
        case ErrorCode::SeedDataCorrupted:
            return "SeedDataCorrupted";
        case ErrorCode::NetworkUnreachable:
            return "NetworkUnreachable";
        case ErrorCode::ConnectionNotEstablished:
            return "ConnectionNotEstablished";
        case ErrorCode::HttpStatusError:
            return "HttpStatusError";
        case ErrorCode::SearchEmptyResult:
            return "SearchEmptyResult";
        case ErrorCode::ExtractionFailed:
            return "ExtractionFailed";
        case ErrorCode::LlmAuthFailed:
            return "LlmAuthFailed";
        case ErrorCode::LlmRateLimited:
            return "LlmRateLimited";
        case ErrorCode::LlmProtocolError:
            return "LlmProtocolError";
        case ErrorCode::ContentValidationFailed:
            return "ContentValidationFailed";
        case ErrorCode::PlatformError:
            return "PlatformError";
    }
    return "UnknownError";
}

struct Error {
    ErrorCode code{ErrorCode::Ok};
    std::string component;
    std::string message;
    int rawCode{0};

    static Error make(ErrorCode c, std::string comp, std::string msg, int raw = 0) {
        return Error{c, std::move(comp), std::move(msg), raw};
    }
};

struct Unexpected {
    Error error;
    explicit Unexpected(Error err) : error(std::move(err)) {}
};

inline Unexpected fail(ErrorCode code,
                       std::string component,
                       std::string message,
                       int rawCode = 0) {
    return Unexpected(Error::make(code, std::move(component), std::move(message), rawCode));
}

template <typename T>
class Result {
    static_assert(!std::is_same_v<T, Error>, "T must not be Error");
    static_assert(!std::is_same_v<T, Unexpected>, "T must not be Unexpected");

public:
    Result(const T& val) : storage_(std::in_place_index<0>, val) {}
    Result(T&& val) noexcept(std::is_nothrow_move_constructible_v<T>)
        : storage_(std::in_place_index<0>, std::move(val)) {}
    Result(const Unexpected& unexp) : storage_(std::in_place_index<1>, unexp.error) {}
    Result(Unexpected&& unexp) noexcept : storage_(std::in_place_index<1>, std::move(unexp.error)) {}

    bool has_value() const noexcept { return storage_.index() == 0; }
    explicit operator bool() const noexcept { return has_value(); }

    T& value() & {
        assert(has_value());
        return std::get<0>(storage_);
    }
    const T& value() const& {
        assert(has_value());
        return std::get<0>(storage_);
    }
    T&& value() && {
        assert(has_value());
        return std::get<0>(std::move(storage_));
    }

    T& operator*() & { return value(); }
    const T& operator*() const& { return value(); }
    T* operator->() { return &value(); }
    const T* operator->() const { return &value(); }

    Error& error() & {
        assert(!has_value());
        return std::get<1>(storage_);
    }
    const Error& error() const& {
        assert(!has_value());
        return std::get<1>(storage_);
    }

private:
    std::variant<T, Error> storage_;
};

template <>
class Result<void> {
public:
    Result() noexcept : storage_(std::in_place_index<0>, std::monostate{}) {}
    Result(const Unexpected& unexp) : storage_(std::in_place_index<1>, unexp.error) {}
    Result(Unexpected&& unexp) noexcept : storage_(std::in_place_index<1>, std::move(unexp.error)) {}

    static Result<void> ok() noexcept { return Result<void>{}; }

    bool has_value() const noexcept { return storage_.index() == 0; }
    explicit operator bool() const noexcept { return has_value(); }

    Error& error() & {
        assert(!has_value());
        return std::get<1>(storage_);
    }
    const Error& error() const& {
        assert(!has_value());
        return std::get<1>(storage_);
    }

private:
    std::variant<std::monostate, Error> storage_;
};

using VoidResult = Result<void>;

} // namespace dailycard
