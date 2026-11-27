# 外部知识与模型网关层设计方案（L5 Gateway）

## 1. 模块定位与职责边界

本模块对应架构分层中的 **L5 外部知识与模型网关层**（`src/gateway/`），负责履行 L3 领域层在 `include/dailycard/ports/i_gateways.hpp` 中定义的外部检索、网页正文提取与大模型协议适配契约。

| 组件类名 | 实现接口 | 单一职责边界 | 严禁越界行为 |
| :--- | :--- | :--- | :--- |
| `CompositeWebSearchEngine`| `ports::IWebSearchEngine` | 调用免 Key DuckDuckGo HTML 端或可选 SearXNG 接口，执行权威技术域名加权与噪声过滤 | 严禁直接操作数据库；严禁自建底层 socket（统一通过 `pal::IHttpClient` 发送请求） |
| `LexborContentExtractor` | `ports::IContentExtractor`| 基于 `lexbor` HTML5 引擎剥离网页导航/广告脚本，提取技术正文与行内代码标记 | 严禁将 `lxb_html_document_t*` 等 C 指针泄漏至模块外部 |
| `AnthropicLlmClient` | `ports::ILlmClient` | 适配 Anthropic Messages API（含**强制 HTTPS 凭据保护、禁重定向**、URL 归一化与 Tool Use 强 Schema 解析） | 严禁通过明文 `http://` 或跨源重定向发送 `x-api-key`；严禁让 JSON 异常穿透边界 |

```mermaid
flowchart LR
    Pipe["L3: CuratorPipeline"]
    subgraph Gateway["L5: src/gateway/"]
        Search["CompositeWebSearchEngine\n(DDG HTML + SearXNG + 权威加权)"]
        Extract["LexborContentExtractor\n(WHATWG HTML5 DOM 降噪清洗)"]
        Llm["AnthropicLlmClient\n(HTTPS Only + No Redirect + Tool-Use)"]
    end
    Http["L6: pal::IHttpClient"]

    Pipe --> Llm
    Pipe --> Search
    Pipe --> Extract
    Search --> Http
    Extract --> Http
    Llm --> Http
```

---

## 2. `CompositeWebSearchEngine`：网页搜索与权威加权设计

### 2.1 双通道检索与自动互备流程
构造器显式注入 `std::shared_ptr<pal::IHttpClient>` 与 `std::shared_ptr<pal::ILogger>`：
1. **入口校验**：校验 `query` 去空白后非空、`maxHits > 0`。
2. **可选 `SearXNG` 优先通道**：
   - 当 `searchCfg.searxngBaseUrl` 非空时，校验其以 `http://` 或 `https://` 开头，规范化拼接 `<baseUrl>/search?q=<urlEncodedQuery>&format=json&language=auto`（该请求不携带任何模型 API 凭据）；
   - 解析返回的 `results[]` 数组（提取 `title`、`url`、`content`）；若请求网络超时或返回空集，记录 `Warn` 日志并平滑回退至默认免 Key 通道。
3. **默认免 Key `DuckDuckGoHtml` 通道**：
   - 请求 `https://html.duckduckgo.com/html/?q=<urlEncodedQuery>`；
   - 使用 `lexbor` DOM/CSS 选择器定位 `.result` 节点下的 `.result__a`（解析标题与真实目标 URL，若含 `uddg=` 重定向参数则执行 URL 解码还原原始地址）及 `.result__snippet` 摘要。

### 2.2 权威技术站点加权与过滤规则
对候选结果计算 `authorityWeight` 并按得分降序截断前 `maxHits` 条：

| 域名类别 | 匹配域名示例 | 加权策略 |
| :--- | :--- | :--- |
| **T1 官方标准与手册** | `cppreference.com`、`man7.org`、`docs.kernel.org`、`kernel.org`、`lwn.net`、`isocpp.org` | `+40` |
| **T2 编译器与系统工程文档**| `gcc.gnu.org`、`llvm.org`、`gnu.org`、`abseil.io`、`boost.org`、`github.com` | `+20` |
| **普通技术页面** | 其他合规 `http(s)://` 技术文章页面 | `+0` |
| **黑名单直接剔除** | 视频流媒体站、登录墙问答聚合农场、非 HTML 二进制下载链接（`.pdf`/`.zip`/`.tar.gz`） | **直接丢弃** |

---

## 3. `LexborContentExtractor`：HTML5 正文降噪提取设计

### 3.1 RAII 资源封装
`lexbor` 为纯 C99 库，模块内部定义专属智能指针删除器确保异常与早返回路径零泄漏：
```cpp
struct LexborDocDeleter {
    void operator()(lxb_html_document_t* doc) const noexcept {
        if (doc != nullptr) {
            lxb_html_document_destroy(doc);
        }
    }
};
using UniqueLexborDoc = std::unique_ptr<lxb_html_document_t, LexborDocDeleter>;
```

### 3.2 四步正文净化流水线
1. **HTTP 拉取与类型校验**：通过 `IHttpClient` 获取网页（`followRedirects = true, maxRedirects = 5`，不携带任何认证凭据），校验状态码 `200 <= status < 300`，且 `content-type` 为空或包含 `text/html` / `text/plain` / `application/xhtml+xml`（响应体超过 `2 MB` 时安全截断）。
2. **噪声节点剪枝**：遍历并从 DOM 树摘除 `script, style, noscript, iframe, svg, canvas, nav, header, footer, aside, form, button` 以及 `.sidebar, .navbar, .toc, .breadcrumb, .advertisement, .cookie-banner` 等噪声元素。
3. **主内容根节点定位**：按优先级依次匹配 `#mw-content-text`（cppreference）、`article`、`main`、`.man-text`、`pre`（man7），均未命中则回退至 `body`。
4. **保真结构化纯文本序列化**：
   - 深度优先遍历主容器：行内短 `<code>` / `<tt>`（`<= 60` 字符）包裹为反引号 `` `symbol` ``；块级标题/段落/列表插入换行；
   - 折叠多余空白并按 UTF-8 码点边界安全截断至 `maxChars`（默认 `2400` 码点）；若有效文本少于 `80` 个码点，返回 `fail(ErrorCode::ExtractionFailed, ...)`。

---

## 4. `AnthropicLlmClient`：凭据安全传输约束与强 Schema 协议设计

### 4.1 凭据传输安全红线（HTTPS 强制与禁重定向）
由于 `AnthropicLlmClient` 请求头携带敏感凭据 `x-api-key`，严格执行以下三项传输约束：
1. **强制 `https://` 传输**：
   - 在 `testConnection`、`planTopics`、`synthesizeGroups` 入口统一校验 `cfg.baseUrl`（忽略首尾空白后）**必须以 `https://` 开头**（大小写不敏感且主机名非空），任何 `http://` 明文地址或其他协议直接拦截并返回 `fail(ErrorCode::InvalidArgument, "AnthropicLlmClient", "Credentialed LLM baseUrl must use https://")`；
2. **严禁跟随 HTTP 重定向**：
   - 构造 `pal::HttpRequest` 时显式设定 **`followRedirects = false, maxRedirects = 0`**。绝对禁止跟随 `301/302/307/308` 重定向转发 `x-api-key`，防止反向代理配置错误或恶意网关通过重定向将 API Key 泄露至第三方域名或降级至明文 `http://`；若服务端返回 `3xx`，直接按 `ErrorCode::HttpStatusError` 报错提示用户填写最终直达的 HTTPS Base URL。
3. **URL 端点归一化 `normalizeMessagesEndpoint(baseUrl)`**：
   - 去除尾部斜杠 `/`；
   - 若已以 `/v1/messages` 结尾 → 原样返回；
   - 若已以 `/v1` 结尾 → 追加 `/messages`；
   - 否则追加 `/v1/messages`。
4. **固定请求头**：
   - `x-api-key: <cfg.apiKey>`
   - `anthropic-version: 2023-06-01`
   - `content-type: application/json`

### 4.2 基于 Tool Use 的确定性结构化输出协议
两次生成调用均使用 Anthropic 原生 `tools` + `tool_choice` 强制输出结构化 JSON：

1. **`planTopics` 工具契约（`emit_search_plan`）**：
   - 结合用户抓取 Prompt 与 `excludedFingerprints`，要求输出 `3~4` 个互不重叠的 C++ / Linux 中高难度切面（`domain`、`focusSummary`、`1~2` 条 `searchQueries`），为后续逐主题取证提供备选缓冲。
2. **`synthesizeGroups` 工具契约（`emit_curated_card_groups`）**：
   - 按序传入 **3 组 `TopicEvidenceBundle`**，每组明确列出主题切面与该组专属已提取文档列表（含精确 `url`、`title`、`content`）；
   - 强制要求输出 3 组卡片与 3 组输入证据一一对应，每张卡片的 `sourceUrl` **必须从本组提供的文档 `url` 列表中原样选取**，标题控制在 `55` 字符以内（硬上限 `60` 码点），正文控制在 `130~195` 字（硬上限 `200` 可见码点）。
3. **连通性测试（`testConnection`）**：
   - 发送最小探测请求（`max_tokens: 8`，消息 `"ping"`，`followRedirects = false`），测量端到端往返耗时 `latencyMs`。

### 4.3 外部响应边界校验与错误码映射
- `401` / `403` → `ErrorCode::LlmAuthFailed`；
- `429` → 未取消时退避重试 1 次，仍为 `429` 返回 `ErrorCode::LlmRateLimited`；
- `500` / `502` / `503` / `529` → 未取消时退避重试 1 次后映射为 `ErrorCode::HttpStatusError`；
- 其他非 `2xx`（含被拦截的 `3xx` 重定向） → `ErrorCode::HttpStatusError`；
- 响应体使用无异常解析 `nlohmann::json::parse(..., nullptr, false)` 校验 `tool_use` 块与全部必填字段，损坏或缺失统一返回 `ErrorCode::LlmProtocolError`。

---

## 5. CMake 模块边界与单元测试要点

- **CMake 目标**：`dc_gateway`（`STATIC` 库）
  - `PUBLIC` 依赖：`dc_contracts`
  - `PRIVATE` 依赖：`lexbor_static`、`nlohmann_json::nlohmann_json`
- **单元测试覆盖**（注入 `MockHttpClient` 离线回放测试）：
  - 验证 `AnthropicLlmClient` 拦截 `http://` 明文地址、强制设定 `followRedirects == false`、端点归一化、Tool Use 解析及 `401`/`429`/`302` 错误映射；
  - 验证 `CompositeWebSearchEngine` 的 DuckDuckGo HTML 链接解码、权威域名提权排序及 SearXNG 故障自动降级；
  - 验证 `LexborContentExtractor` 对复杂网页脚本/侧边栏的剥离效果、行内 `` `code` `` 保留及畸形 HTML 零内存泄漏。
