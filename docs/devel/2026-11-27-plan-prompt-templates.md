# 多 Prompt 模板管理与实用进阶模板实现计划（2026-11-27）

## 1. 目标范围

依据 [2026-11-27-design-prompt-templates.md](./2026-11-27-design-prompt-templates.md)，完成实用进阶内置 Prompt 模板新增、跨层多模板管理契约演进、网关难度硬编码解耦、设置页多模板 UI 改造及全量测试验证。

---

## 2. 分步实施清单

### 步骤 1：创建实用进阶内置 Prompt 模板
1. 新增 `resources/prompts/practical_curator.md`：定位面向初级/初中级工程师的日常研发高频机制与踩坑实战，难度较 `default_curator.md` 下调一档但保持因果机制深度与 3×3 递进规范。
2. 保留 `resources/prompts/default_curator.md` 作为高阶深水区内置模板。

### 步骤 2：升级 C++ 契约、持久层、领域层与网关层
1. 更新公开契约：
   - `include/dailycard/domain/entities.hpp`：定义 `PromptTemplate` 与 `PromptCatalog`；
   - `include/dailycard/ports/i_repositories.hpp`：升级 `IPromptStore` 为多模板存取契约；
   - `include/dailycard/domain/services.hpp`：升级 `IPromptService` 为多模板业务服务契约。
2. 更新 L4 `FilePromptTemplateStore`（`src/persistence/asset_stores.{hpp,cpp}`）：
   - 加载 `builtin-practical`（默认激活）与 `builtin-deep` 两份内置模板；
   - 读写 `<configDir>/prompt_templates.json`，支持自定义模板增删改、切换激活项、内置只读保护、删除激活项自动回退及旧版 `custom_curator.md` 无损迁移；
   - 增加内部互斥锁保证后台策展与前端操作并发安全。
3. 更新 L3 `PromptService` 与 `CuratorPipeline`（`src/domain/`）：
   - 在 `PromptService` 校验模板名称 `[1, 40]` 码点与正文 `[50, 8000]` 码点，联动低水位检查；
   - `CuratorPipeline::runBatch` 改为通过 `loadActivePrompt()` 获取当前选中的模板内容，并将进度文案去特定领域硬编码。
4. 更新 L5 `AnthropicLlmClient::planTopics`（`src/gateway/anthropic_llm_client.cpp`）：
   - 将工具描述与用户指令中的“深水区/中高难度”改为严格遵循系统提示词（System Prompt）的受众与难度要求。

### 步骤 3：升级 L2 表现层 IPC 与 L1 前端设置页
1. 更新 `src/presentation/view_model_serializer*.{hpp,cpp}` 与 `src/presentation/json_ipc_router.cpp`：
   - 实现 `toJsonPromptCatalog` 序列化；
   - 对接 `prompt.getCatalog`、`prompt.select`、`prompt.create`、`prompt.update`、`prompt.delete` 五个 RPC 路由并做好入参校验。
2. 更新前端 `web-ui/`：
   - `web-ui/src/contracts/ipc.ts`：定义 `PromptTemplateDto`、`PromptCatalogDto` 与新 RPC 映射；
   - `web-ui/src/bridge/mockTransport.ts`：同步引入两份内置 `.md?raw` 模板并完整实现多模板持久化仿真；
   - `web-ui/src/utils/dom.ts` & `web-ui/src/views/settingsView.ts`：重构「抓取 Prompt」页签，支持多模板胶囊切换、查看内置模板、基于现有模板复制新建、从零新建自定义模板、编辑保存、切换生效模板及两步确认删除。

### 步骤 4：自动化测试与构建验证
1. 更新并扩充 `tests/persistence/persistence_test.cpp`、`tests/domain/domain_test.cpp`、`tests/presentation/presentation_test.cpp`：
   - 验证双内置模板加载且默认激活 `builtin-practical`；
   - 验证自定义模板新增、切换、修改、删除回退、内置只读拦截、名称/长度越界拒绝及旧版 `custom_curator.md` 自动迁移；
   - 验证 `JsonIpcRouter` 新 `prompt.*` 路由正常响应与错误入参拦截。
2. 执行前端 `typecheck` + `build` 与 C++ `cmake --build` + `ctest` 全量回归。

---

## 3. 验收标准

1. `npm --prefix web-ui run typecheck` 与 `npm --prefix web-ui run build` 零错误通过；
2. `cmake --build build -j` 零警告/零错误通过，公开契约与领域层保持零第三方库头文件污染；
3. `ctest --test-dir build --output-on-failure` 全部测试套件 100% 通过。
