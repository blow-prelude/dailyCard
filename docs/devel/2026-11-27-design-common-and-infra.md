# 公共基础契约与跨平台通用设施设计方案（Common & L6 Infra）

## 1. 模块定位与职责边界

本模块提供全项目共享的**平台无关基础值类型、跨层错误传递契约**（`include/dailycard/common/`）以及**不依赖特定桌面 GUI 的跨平台通用基础设施实现**（`include/dailycard/pal/` 中的通用设施契约 + `src/infra/` 实现）。

| 子模块归属 | 目录路径 | 单一职责边界 | 严禁越界行为 |
| :--- | :--- | :--- | :--- |
| **公共基础契约** | `include/dailycard/common/` | 定义统一结果类型 `Result<T>`、错误枚举 `ErrorCode`、取消令牌 `CancelToken`、抽象时钟 `IClock` | 除统一结果库 `tl::expected` 外，严禁引入任何第三方库或 OS 头文件；不含任何业务逻辑 |
| **通用设施契约** | `include/dailycard/pal/`<br/>*(通用子集)* | 定义 `IHttpClient`、`ILogger`、`ITaskScheduler` 纯虚接口及纯值传输结构体 | 严禁暴露 `cpr`、`curl`、`spdlog` 等底层实现类型 |
| **通用设施实现** | `src/infra/` | 封装 `libcpr/cpr`、`spdlog`、标准库工作线程池与周期定时器，将第三方异常收敛转化为 `Result<T>` | 严禁感知知识卡片、打卡状态机、Anthropic 报文或 SQL 表结构 |

---

## 2. 公共基础契约详细设计（`include/dailycard/common/`）

### 2.1 统一结果类型与错误域（`common/result.hpp`）

遵循项目公约「在接口入口做边界校验、禁止第三方异常穿透接口」规范，采用 `tl::expected` 作为全项目唯一的统一结果类型封装：

<a id="review-result-contract"></a>

> **评审意见（P1，待处理）｜统一结果类型与公开头文件约束**
>
> `common/result.hpp` 直接包含 `<tl/expected.hpp>`，领域服务和仓储端口都会间接引入它。若 `dc_contracts` 不传递依赖，相关目标缺少头文件搜索路径。若传递依赖，则违反公约对公开契约和 L3 禁用第三方头文件的要求。请确定符合公约的结果类型，统一修订公开头文件、领域契约和 CMake 依赖。[项目公约 §3](../../AGENTS.md#3-架构分层与模块解耦规范)

```cpp
#pragma once
#include <string>
#include <tl/expected.hpp>
#include <utility>

namespace dailycard {

enum class ErrorCode {
    Ok = 0,
    // 通用与入参校验错误
    InvalidArgument,         // 接口边界入参校验不合法（如空 ID、非法时间格式、非法 URL）
    NotFound,                // 请求的卡片、周期或配置项不存在
    Cancelled,               // 协作式取消令牌已触发（如应用退出或主动中断）

    // L4 持久化边界错误
    StorageIoError,          // SQLite 读写失败、文件 I/O 异常或权限不足
    SchemaMigrationFailed,   // 数据库版本升级脚本执行失败
    SeedDataCorrupted,       // 内置种子卡 JSON 格式或字段不满足契约

    // L5/L6 网络与外部网关边界错误
    NetworkUnreachable,      // DNS 失败、连接拒绝或请求超时
    HttpStatusError,         // 非预期 HTTP 状态码
    SearchEmptyResult,       // 搜索引擎未返回可用技术网页结果
    ExtractionFailed,        // HTML 解析失败或提取后有效正文为空
    LlmAuthFailed,           // Anthropic 401/403 鉴权失败或 Key 无效
    LlmRateLimited,          // Anthropic 429 速率或配额受限
    LlmProtocolError,        // LLM 响应缺失预期 Tool Use 结构或 JSON 语法损坏
    ContentValidationFailed, // 生成内容违背 3x3 结构、超 200 字上限或命中去重黑名单

    // L7 平台宿主错误
    PlatformError            // 原生窗口、WebView 或系统托盘调用失败
};

struct Error {
    ErrorCode code{ErrorCode::Ok};
    std::string component;   // 错误源组件标识，如 "CprHttpClient" / "SqliteCardRepo"
    std::string message;     // 可读诊断描述
    int rawCode{0};          // 底层原始状态码（如 HTTP 502、SQLite 错误码）

    static Error make(ErrorCode c, std::string comp, std::string msg, int raw = 0) {
        return Error{c, std::move(comp), std::move(msg), raw};
    }
};

template <typename T>
using Result = tl::expected<T, Error>;

using VoidResult = tl::expected<void, Error>;

inline tl::unexpected<Error> fail(ErrorCode code,
                                  std::string component,
                                  std::string message,
                                  int rawCode = 0) {
    return tl::unexpected<Error>(
        Error::make(code, std::move(component), std::move(message), rawCode));
}

} // namespace dailycard
```

---

### 2.2 协作式取消令牌（`common/cancel_token.hpp`）

用于主程序退出或请求超时时，无锁、安全地通知后台网页抓取与 LLM 合成线程提前终止：

```cpp
#pragma once
#include <atomic>
#include <memory>

namespace dailycard {

class CancelToken {
public:
    CancelToken() = default;
    explicit CancelToken(std::shared_ptr<const std::atomic<bool>> flag) noexcept
        : flag_(std::move(flag)) {}

    bool isCancelled() const noexcept {
        return flag_ != nullptr && flag_->load(std::memory_order_acquire);
    }

private:
    std::shared_ptr<const std::atomic<bool>> flag_;
};

class CancelSource {
public:
    CancelSource() : flag_(std::make_shared<std::atomic<bool>>(false)) {}

    CancelToken token() const noexcept { return CancelToken{flag_}; }
    void cancel() noexcept { flag_->store(true, std::memory_order_release); }
    bool isCancelled() const noexcept { return flag_->load(std::memory_order_acquire); }

private:
    std::shared_ptr<std::atomic<bool>> flag_;
};

} // namespace dailycard
```

---

### 2.3 抽象时钟契约（`common/i_clock.hpp`）

由于 C++17 标准库中 `localtime_r`（POSIX）与 `localtime_s`（Windows MSVC）存在平台差异，且核心业务层的 `13:30` 周期翻转逻辑需要确定性单元测试，统一由 `IClock` 屏蔽本地时区日历分解细节：

```cpp
#pragma once
#include <chrono>
#include <string>

namespace dailycard {

struct LocalDateTime {
    int year{2026};
    int month{1};   // 1..12
    int day{1};     // 1..31
    int hour{0};    // 0..23
    int minute{0};  // 0..59
    int second{0};  // 0..59
};

class IClock {
public:
    virtual ~IClock() = default;
    IClock(const IClock&) = delete;
    IClock& operator=(const IClock&) = delete;

    virtual std::chrono::system_clock::time_point now() const = 0;
    virtual LocalDateTime localNow() const = 0;
    // 输出标准 UTC ISO-8601 字符串，如 "2026-11-27T05:30:00Z"
    virtual std::string utcNowIso8601() const = 0;

protected:
    IClock() = default;
};

} // namespace dailycard
```

---

## 3. L6 通用基础设施契约设计（`include/dailycard/pal/`）

### 3.1 HTTP 客户端契约（`pal/i_http_client.hpp`）

L5 搜索引擎、HTML 提取器与 Anthropic 客户端均仅依赖此接口，不直接接触 `libcurl` 或 `cpr`：

```cpp
#pragma once
#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include <map>
#include <string>

namespace dailycard::pal {

struct HttpRequest {
    std::string method{"GET"}; // "GET" | "POST"
    std::string url;
    std::map<std::string, std::string> headers;
    std::string body;
    int connectTimeoutMs{8000};
    int transferTimeoutMs{45000};
    bool followRedirects{true};
    int maxRedirects{5};
};

struct HttpResponse {
    int statusCode{0};
    std::map<std::string, std::string> headers; // Header 键统一转小写存储
    std::string body;
    std::string finalUrl;
    int elapsedMs{0};
};

class IHttpClient {
public:
    virtual ~IHttpClient() = default;
    IHttpClient(const IHttpClient&) = delete;
    IHttpClient& operator=(const IHttpClient&) = delete;

    virtual Result<HttpResponse> execute(const HttpRequest& request,
                                         const CancelToken& cancelToken) = 0;

protected:
    IHttpClient() = default;
};

} // namespace dailycard::pal
```

### 3.2 日志与后台任务调度契约（`pal/i_logger.hpp` & `pal/i_task_scheduler.hpp`）

```cpp
// include/dailycard/pal/i_logger.hpp
#pragma once
#include <string_view>

namespace dailycard::pal {

enum class LogLevel { Trace, Debug, Info, Warn, Error };

class ILogger {
public:
    virtual ~ILogger() = default;
    ILogger(const ILogger&) = delete;
    ILogger& operator=(const ILogger&) = delete;

    virtual void log(LogLevel level,
                     std::string_view component,
                     std::string_view message) noexcept = 0;

protected:
    ILogger() = default;
};

} // namespace dailycard::pal
```

```cpp
// include/dailycard/pal/i_task_scheduler.hpp
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>

namespace dailycard::pal {

using TimerTaskId = std::uint64_t;

class ITaskScheduler {
public:
    virtual ~ITaskScheduler() = default;
    ITaskScheduler(const ITaskScheduler&) = delete;
    ITaskScheduler& operator=(const ITaskScheduler&) = delete;

    // 投递一次性后台异步任务（由固定容量工作线程池执行）
    virtual void postBackground(std::function<void()> task) = 0;

    // 注册周期性后台唤醒任务（用于每 15 秒巡检一次每日 13:30 打卡重置状态）
    virtual TimerTaskId scheduleEvery(std::chrono::milliseconds interval,
                                      std::function<void()> task) = 0;

    virtual void cancelTimer(TimerTaskId id) = 0;

    // 优雅停机：停止接收新任务，唤醒定时线程并等待当前执行中的工作线程退出
    virtual void shutdown() = 0;

protected:
    ITaskScheduler() = default;
};

} // namespace dailycard::pal
```

---

## 4. `src/infra/` 具象组件实现规范

### 4.1 `CprHttpClient`（基于 `libcpr/cpr`）
1. **入口边界校验**：
   - 校验 `request.url` 非空且以 `http://` 或 `https://` 开头，否则直接返回 `fail(ErrorCode::InvalidArgument, ...)`；
   - 校验 `request.method` 属于支持集合（`GET` / `POST`），校验超时参数 `> 0`。
2. **传输与取消集成**：
   - 默认注入合规桌面浏览器/工具 `User-Agent` 及 `Accept-Encoding: gzip, deflate`；
   - 通过 `cpr::ProgressCallback` 挂载 `cancelToken.isCancelled()` 检查：一旦返回 `true`，在 libcurl 进度回调中立即中止连接并返回 `ErrorCode::Cancelled`，确保点击“退出应用”时不会因慢速网页请求挂起数秒。
3. **错误边界收敛**：
   - `cpr::ErrorCode::OPERATION_TIMEDOUT` / `COULDNT_RESOLVE_HOST` / `COULDNT_CONNECT` → 统一映射为 `ErrorCode::NetworkUnreachable`；
   - HTTP 连接本身成功时（即便状态码为 `401`/`429`/`500`）正常返回 `HttpResponse`，交由上层协议客户端（如 `AnthropicLlmClient`）按业务语义解析响应体中的错误详情。

### 4.2 `SpdlogLogger`（基于 `gabime/spdlog`）
- 构造时通过构造器注入 `IPlatformPaths::cacheDir()`，配置双 Sink：
  1. `stdout_color_sink_mt`（开发调试终端输出）；
  2. `rotating_file_sink_mt`（路径 `<cacheDir>/logs/dailycard.log`，单文件上限 `5 MB`，保留最近 `3` 个滚动文件）。
- 内部 `try-catch` 兜底日志格式化与磁盘满异常，严格履行 `noexcept` 承诺。

### 4.3 `SystemClock` 与 `ThreadPoolScheduler`
- **`SystemClock`**：基于 `std::chrono::system_clock` 实现；仅在此单个 `.cpp` 内使用平台安全函数（POSIX `localtime_r` / Win32 `localtime_s`）填充 `LocalDateTime`，彻底隔离平台宏。
- **`ThreadPoolScheduler`**：
  - 采用轻量固定线程数（默认 `2` 个工作线程 + `1` 个 `std::condition_variable::wait_until` 定时调度线程），无需引入重型协程框架（遵循 KISS 原则）；
  - `shutdown()` 设置退出标志并 `notify_all()`，随后 `join()` 全部后台线程。

---

## 5. CMake 模块边界与单元测试要点

- **CMake 目标**：`dc_infra`（`STATIC` 库）
  - `PUBLIC` 依赖：`dc_contracts`
  - `PRIVATE` 依赖：`cpr::cpr`、`spdlog::spdlog`、`Threads::Threads`
- **单元测试覆盖**：
  - 测试 `CprHttpClient` 对非法 URL 入参的边界拦截与 `CancelToken` 提前取消行为；
  - 测试 `ThreadPoolScheduler` 的并发投递、周期触发、定时器取消及 `shutdown()` 无死锁退出。
