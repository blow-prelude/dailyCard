# 外部知识与模型网关层设计方案（L5 Gateway）

## 1. 模块定位与职责边界

本模块对应架构分层中的 **L5 外部知识与模型网关层**（`src/gateway/`），负责履行 L3 领域层在 `include/dailycard/ports/i_gateways.hpp` 中定义的外部检索、网页正文提取与大模型协议适配契约。

| 组件类名 | 实现接口 | 单一职责边界 | 严禁越界行为 |
| :--- | :--- | :--- | :--- |
| `CompositeWebSearchEngine`| `ports::IWebSearchEngine` | 调用免 Key DuckDuckGo HTML 端或可选 SearXNG 接口，执行权威技术域名加权与噪声过滤 | 严禁直接操作数据库；严禁自建底层 socket（统一通过 `pal::IHttpClient` 发送请求） |
| `LexborContentExtractor` | `ports::IContentExtractor`| 基于 `lexbor` HTML5 引擎剥离网页导航/广告脚本，提取技术正文与行内代码标记 | 严禁将 `lxb_html_document_t*` 等 C 指针泄漏至模块外部 |
| `AnthropicLlmClient` | `ports::ILlmClient` | 适配 Anthropic Messages API（含自定义网关 URL 归一化与 Tool Use 结构化输出解析） | 严禁决定何时触发抓取或将未校验的 JSON 异常抛给调用方 |

```mermaid
flowchart LR
    Pipe["L3: CuratorPipeline"]
    subgraph Gateway["L5: src/gateway/"]
        Search["CompositeWebSearchEngine\n(DDG HTML + SearXNG + 权威加权)"]
        Extract["LexborContentExtractor\n(WHATWG HTML5 DOM 降噪清洗)"]
        Llm["AnthropicLlmClient\n(Messages API + Tool-Use Schema)"]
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
   - 当 `searchCfg.searxngBaseUrl` 非空时，规范化拼接 `<baseUrl>/search?q=<urlEncodedQuery>&format=json&language=auto`；
   - 解析返回的 `results[]` 数组（提取 `title`、`url`、`content`）；若请求网络超时或返回空集，记录 `Warn` 日志并平滑回退至默认免 Key 通道。
3. **默认免 Key `DuckDuckGoHtml` 通道**：
   - 请求 `https://html.duckduckgo.com/html/?q=<urlEncodedQuery>`；
   - 使用 `lexbor` CSS Selector 定位每个 `.result` 节点下的 `.result__a`（解析标题与真实目标 URL，若含 `uddg=` 重定向参数则执行 URL 解码还原原始地址）及 `.result__snippet` 摘要。

### 2.2 权威技术站点加权与过滤规则
为确保推送的 C++ / Linux 知识点扎根于权威一手资料而非低质营销号转载，对候选结果计算 `authorityWeight` 并按得分降序截断前 `maxHits` 条：

| 域名类别 | 匹配域名示例 | 加权策略 |
| :--- | :--- | :--- |
| **T1 官方标准与手册** | `cppreference.com`、`man7.org`、`docs.kernel.org`、`kernel.org`、`lwn.net`、`isocpp.org` | `+40` |
| **T2 编译器与系统工程文档**| `gcc.gnu.org`、`llvm.org`、`gnu.org`、`abseil.io`、`boost.org`、`github.com` | `+20` |
| **普通技术博客** | 其他合规 HTTPS 技术文章页面 | `+0` |
| **黑名单直接剔除** | 视频流媒体站、纯问答登录墙站点、聚合内容农场、非 HTML 二进制下载链接（`.pdf`/`.zip`） | **直接丢弃** |

---

## 3. `LexborContentExtractor`：HTML5 正文降噪提取设计

### 3.1 RAII 资源封装
`lexbor` 为纯 C99 库，模块内部定义专属智能指针删除器：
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
1. **HTTP 拉取与类型校验**：通过 `IHttpClient` 获取网页，校验状态码 `200 <= status < 300`，且 `content-type` 为 `text/html` 或 `text/plain`（响应体超过 `2 MB` 时截断防异常大网页膨胀内存）。
2. **噪声节点剪枝**：编译 `lexbor` 选择器列表：
   `script, style, noscript, iframe, svg, canvas, nav, header, footer, aside, form, button, .sidebar, .navbar, .toc, .breadcrumb, .advertisement, .cookie-banner`
   遍历匹配节点并从 DOM 树摘除。
3. **主内容根节点定位**：按优先级依次查询：
   - `#mw-content-text`（精准命中 cppreference 正文区）
   - `article`
   - `main`
   - `.man-text, pre`（精准命中 `man7.org` 手册页主体）
   - 若均未命中则回退至 `body`。
4. **保真结构化纯文本序列化**：
   - 深度优先遍历主容器：
     - 遇到行内 `<code>` / `<tt>` 节点且长度 `<= 60` 字符时，输出为反引号包裹格式 `` `symbol` ``，帮助后续 LLM 准确保留函数名、宏与内核参数；
     - 遇到 `<h1..h4>`、`<p>`、`<li>`、`<pre>` 在段尾插入单个换行符；
   - 折叠连续多余空白行，按 UTF-8 字符边界安全截断至 `maxChars`（默认 `2400` 字）；若清洗后有效文本少于 `80` 字符，返回 `fail(ErrorCode::ExtractionFailed, ...)`。

---

## 4. `AnthropicLlmClient`：接口协议适配与强 Schema 约束设计

### 4.1 Base URL 兼容归一化与鉴权头
- **URL 归一化函数 `normalizeMessagesEndpoint(baseUrl)`**：
  - 去除尾部斜杠 `/`；
  - 若已以 `/v1/messages` 结尾 → 原样返回；
  - 若已以 `/v1` 结尾 → 追加 `/messages`；
  - 否则追加 `/v1/messages`（无缝兼容官方地址及各类第三方 Anthropic 转发代理）。
- **请求头**：
  - `x-api-key: <cfg.apiKey>`
  - `anthropic-version: 2023-06-01`
  - `content-type: application/json`

<a id="review-api-key-transport"></a>

> **评审意见（P1，待处理）｜模型 API Key 的传输约束**
>
> 领域配置允许 `http://` 地址，模型网关会为请求添加 `x-api-key`。配置明文代理地址时，凭据会随请求明文传输。请规定带凭据的模型请求使用 HTTPS，并明确重定向时是否允许跟随以及何时可以转发凭据。[领域配置契约](./2026-11-27-design-domain-core.md)

### 4.2 基于 Tool Use 的确定性结构化输出协议
为杜绝模型在回复中夹杂寒暄废话或破坏 JSON 语法，两次模型调用均使用 Anthropic 原生 `tools` + `tool_choice` 强制输出结构化 JSON：

#### （1）`planTopics` 工具契约：`emit_search_plan`
- **System Prompt**：注入用户配置的抓取 Prompt 模板 + 强约束指令（选取 3 个互不重叠的 C++ / Linux 中高难度切面，避开 `excludedFingerprints`）。
- **强制工具输入 Schema**：
  ```json
  {
    "name": "emit_search_plan",
    "description": "输出 3 个互不重叠的 C++/Linux 面试深水区检索主题计划",
    "input_schema": {
      "type": "object",
      "required": ["topics"],
      "properties": {
        "topics": {
          "type": "array",
          "minItems": 3,
          "maxItems": 3,
          "items": {
            "type": "object",
            "required": ["domain", "focusSummary", "searchQueries"],
            "properties": {
              "domain": { "type": "string" },
              "focusSummary": { "type": "string" },
              "searchQueries": {
                "type": "array",
                "minItems": 1,
                "maxItems": 2,
                "items": { "type": "string" }
              }
            }
          }
        }
      }
    }
  }
  ```

#### （2）`synthesizeGroups` 工具契约：`emit_curated_card_groups`
- **输入上下文**：附带阶段二提取的权威网页参考片段（包含 `url`、`title` 与 `cleanContent`）+ 已学与在途去重指纹清单。
- **强制工具输入 Schema**：要求输出 `groups` 数组（固定 3 组），每组包含 `domain` 与固定 3 张递进卡片（`stepIndex: 1..3`、`title`、`body`、`topicKey`、`sourceUrl`），其中明确声明 `body` 必须控制在 `130~195` 字以内（严禁超过 `200` 字）。

#### （3）连通性测试（`testConnection`）
- 发送极小开销探测请求（`max_tokens: 8`，消息 `"ping"`），测量端到端往返耗时 `latencyMs`，用于前端设置面板「测试连通性」即时校验。

### 4.3 外部响应边界校验与错误码映射
1. **HTTP 状态码映射**：
   - `401` / `403` → `ErrorCode::LlmAuthFailed`（提取响应 JSON 中 `error.message` 反馈给用户）；
   - `429` → 若未取消，执行一次短退避重试（`1.5s`），仍为 `429` 则返回 `ErrorCode::LlmRateLimited`；
   - `500` / `502` / `503` / `529` → 执行一次退避重试后映射为 `ErrorCode::HttpStatusError`。
2. **报文结构边界校验**：
   - 解析 `content[]` 数组查找 `type == "tool_use"` 且 `name` 匹配预期工具名的块；
   - 校验所有必填字符串字段存在且类型正确，缺失或类型不符一律返回 `ErrorCode::LlmProtocolError`（使用 `nlohmann::json::parse(..., nullptr, false)` 无异常模式或边界 `try-catch` 拦截）。

---

## 5. CMake 模块边界与单元测试要点

- **CMake 目标**：`dc_gateway`（`STATIC` 库）
  - `PUBLIC` 依赖：`dc_contracts`
  - `PRIVATE` 依赖：`lexbor_static`、`nlohmann_json::nlohmann_json`
- **单元测试覆盖**（注入 `MockHttpClient` 离线回放真实网页与 API 报文样本）：
  - 验证 `AnthropicLlmClient` 对多种自定义 `Base URL` 形态的端点拼接、Tool Use 响应解析及 `401`/`429` 错误映射；
  - 验证 `CompositeWebSearchEngine` 的 DuckDuckGo HTML 链接解码、`cppreference`/`man7` 域名提权排序及 SearXNG 故障自动降级；
  - 验证 `LexborContentExtractor` 对复杂网页脚本/侧边栏的剥离效果、行内 `` `code` `` 保留以及超大/畸形 HTML 下的零内存泄漏表现。
