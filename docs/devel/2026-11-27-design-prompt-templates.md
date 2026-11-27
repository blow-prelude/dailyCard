# 多 Prompt 模板管理与实用进阶模板设计方案（2026-11-27）

## 1. 背景与设计目标

1. **痛点背景**：
   - 既有系统仅内置单一一份高难度面试深水区提示词（`resources/prompts/default_curator.md`），大量聚焦编译器 ABI 细节、弱内存序指令及内核冷门路径，对初级/初中级工程师的日常研发成长实用性不足；
   - 设置页仅支持对单一文本覆盖修改与重置，缺乏多模板并存、一键切换及手动新增自定义模板的能力。
2. **核心目标**：
   - **新增难度低一档但保有机制深度的内置模板**（`resources/prompts/practical_curator.md`）：面向初级/初中级工程师，紧贴日常编码高频踩坑、Code Review 典型缺陷与线上排障，讲透底层因果机制与工程最佳实践，并将其设为**默认激活模板**；
   - **保留原高阶深水区内置模板**（`resources/prompts/default_curator.md`）：供冲击高阶面试或深挖底层细节时随时切换；
   - **支持多 Prompt 模板管理**：用户在设置页可浏览全部内置与自定义模板、一键切换当前生效模板、手动新建（或基于现有模板复制新建）自定义模板、编辑保存与删除自定义模板；
   - **消除网关层难度硬编码**：将 `AnthropicLlmClient::planTopics` 与 `CuratorPipeline` 中硬编码的“深水区/中高难度”提示语改为中立遵循当前激活的系统提示词，使模型严格服从所选模板的受众与难度设定。

---

## 2. 架构分层职责对齐

严格遵循 `AGENTS.md` 单一职责纵向分层与面向接口编程（DIP）规范：

| 层级 | 涉及文件 | 职责边界 |
| :--- | :--- | :--- |
| **内置资源** | `resources/prompts/practical_curator.md`<br/>`resources/prompts/default_curator.md` | 存放只读内置预设 Prompt 模板正文 |
| **公开契约** | `include/dailycard/domain/entities.hpp`<br/>`include/dailycard/domain/services.hpp`<br/>`include/dailycard/ports/i_repositories.hpp` | 定义纯标准库值对象 `PromptTemplate`、`PromptCatalog` 及 `IPromptStore`、`IPromptService` 纯虚接口（零三方头文件泄漏） |
| **L4 持久层** | `src/persistence/asset_stores.hpp/.cpp` | `FilePromptTemplateStore` 线程安全加载内置预设与 `<configDir>/prompt_templates.json`（兼容旧版 `custom_curator.md` 无损迁移），持久化激活 ID 与自定义模板列表 |
| **L3 领域层** | `src/domain/daily_card_service.hpp/.cpp`<br/>`src/domain/curator_pipeline.cpp` | `PromptService` 执行模板名称 `[1, 40]` 与正文 `[50, 8000]` UTF-8 码点边界校验及低水位补货联动；`CuratorPipeline` 读取当前激活模板驱动策展 |
| **L5 网关层** | `src/gateway/anthropic_llm_client.cpp` | `planTopics` 去除“深水区/中高难度”硬编码措辞，完全对齐传入的 `promptTemplate` |
| **L2 表现层** | `src/presentation/json_ipc_router.cpp`<br/>`src/presentation/view_model_serializer*.{hpp,cpp}` | 编解码 `PromptCatalog` 并路由 `prompt.getCatalog` / `prompt.select` / `prompt.create` / `prompt.update` / `prompt.delete` |
| **L1 视图层** | `web-ui/src/contracts/ipc.ts`<br/>`web-ui/src/views/settingsView.ts`<br/>`web-ui/src/bridge/mockTransport.ts` | 设置页多模板切换胶囊栏、新建/复制新建/编辑/启用/二次确认删除交互及独立仿真层对齐 |

---

## 3. 核心契约与存储格式设计

### 3.1 领域值对象与服务契约

```cpp
struct PromptTemplate {
    std::string id;
    std::string name;
    std::string content;
    bool isBuiltin{false};
};

struct PromptCatalog {
    std::string activeId;
    std::vector<PromptTemplate> templates;
};
```

- **内置模板固定标识与顺序**：
  1. `builtin-practical`：**工程实战进阶（初中级实用）** → 对应 `resources/prompts/practical_curator.md`（**默认激活**）
  2. `builtin-deep`：**底层深水区追问（中高阶面试）** → 对应 `resources/prompts/default_curator.md`
- **边界校验规则（L3 `PromptService` & L4 `FilePromptTemplateStore`）**：
  - `name`：去除首尾 ASCII 空白后，合法 UTF-8 码点数在 `[1, 40]` 之间；
  - `content`：去除首尾 ASCII 空白后，合法 UTF-8 码点数在 `[50, 8000]` 之间；
  - 内置模板（`isBuiltin == true`）只读保护，禁止覆盖更新或删除；用户自定义模板上限 50 份；
  - 删除当前处于激活态的自定义模板时，`activeId` 自动回退至默认内置模板 `builtin-practical`。

### 3.2 本地配置文件格式（`<configDir>/prompt_templates.json`）

```json
{
  "version": 1,
  "activeId": "builtin-practical",
  "customTemplates": [
    {
      "id": "custom-1732693000-1",
      "name": "C++ 网络与并发实战",
      "content": "..."
    }
  ]
}
```

- **旧版兼容迁移**：若 `prompt_templates.json` 尚不存在，而旧版 `<configDir>/custom_curator.md` 存在且非空，自动将其装载为 `{ id: "custom-legacy", name: "自定义模板（已迁移）" }` 并设为当前激活项，避免升级丢失用户原有微调内容。
- **并发安全**：`FilePromptTemplateStore` 内部持有 `std::mutex`，序列化 UI 线程读写与后台策展线程 `loadActivePrompt()` 访问。

---

## 4. 实用进阶内置模板设计（`practical_curator.md`）

针对初级/初中级工程师的真实成长曲线，按以下四条准则构建：

1. **紧贴日常研发高频场景**：聚焦容器与迭代器失效、RAII 与智能指针所有权、`string_view`/临时对象生命周期、互斥锁与条件变量正确姿势、TCP 粘包/半包/超时/`CLOSE_WAIT`、文件描述符与缓冲刷盘、常用排障工具（GDB / `strace` / `lsof`）原理等高频实用主题；剔除冷门编译器 ABI 偏移与生僻内核源码细节，同时严禁退化为纯语法概念背诵。
2. **保留机制深度（知其然且知其所以然）**：要求用直白清晰的语言讲透“为什么这样写会出 Bug”背后的内存布局、对象生命周期或内核缓冲区流转因果。
3. **3×3 实战递进结构**：
   - `Step 1`：从日常编码易错现象或核心机制切入，讲清工作原理；
   - `Step 2`：剖析边界条件、生命周期或并发场景下的踩坑原因与真实后果；
   - `Step 3`：给出可直接落地的现代工程最佳实践、标准库惯用法或线上定位手段。
4. **单卡输出规格与校验一致**：追问式标题 `<= 60` 字符，正文去除行内标记后严格落在 `[50, 200]` 可见码点区间。

---

## 5. 前后端 IPC 协议与交互流程

所有 `prompt.*` 方法统一返回最新权威快照 `PromptCatalogDto`，消除前端本地状态漂移：

| RPC 方法 | 请求参数 `params` | 返回结果 `result` | 说明 |
| :--- | :--- | :--- | :--- |
| `prompt.getCatalog` | `{}` | `PromptCatalogDto` | 获取当前激活 ID 与完整模板列表（内置在前，自定义在后） |
| `prompt.select` | `{ id: string }` | `PromptCatalogDto` | 切换当前生效的抓取 Prompt 模板 |
| `prompt.create` | `{ name: string, content: string, setActive?: boolean }` | `PromptCatalogDto` | 新增自定义模板（默认创建后直接设为当前使用） |
| `prompt.update` | `{ id: string, name: string, content: string }` | `PromptCatalogDto` | 保存对自定义模板名称与正文的修改 |
| `prompt.delete` | `{ id: string }` | `PromptCatalogDto` | 删除指定自定义模板（若正处于激活态则自动回退至默认模板） |

### 设置页「抓取 Prompt」面板交互要点
- **顶部模板选择栏**：以紧凑胶囊按钮展示所有模板（当前生效模板带醒目圆点标识，内置模板附带「内置」标签），末尾提供「`+ 新建模板`」按钮；
- **模板标题与快捷操作栏**：
  - 查看内置模板时显示只读名称、「基于此模板新建」按钮及「设为当前使用」按钮（若未激活）；
  - 查看自定义模板时提供可编辑名称输入框、「设为当前使用」按钮（若未激活）及免原生弹窗阻塞的两步「删除 / 确认删除」按钮；
  - 新建模板模式下提供名称输入框、正文编辑区、「取消」与「保存并启用」按钮；
- **异常提示闭环**：所有 RPC 调用捕获校验错误并通过顶部反馈横幅高亮提示。
