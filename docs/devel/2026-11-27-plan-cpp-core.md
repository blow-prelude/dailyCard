# DailyCard C++ 核心层实现计划（2026-11-27）

## 1. 目标与边界范围

基于已完成 10 项评审闭环的设计体系（见 [cpp_core_design.md](./cpp_core_design.md)），在独立工作树 `.worktree/cpp-core` 内完成 **DailyCard C++ 跨平台核心层** 的完整代码实现、CMake 模块化构建体系与自动化单元测试验证：

- **包含模块**：
  1. `dc_contracts`（`include/dailycard/{common,domain,ports,pal,presentation}`）：零第三方库头文件的公开契约层；
  2. `dc_infra`（`src/infra/`）：`CprHttpClient`、`SpdlogLogger`、`SystemClock`、`ThreadPoolScheduler` 及跨平台本地混淆器 `LocalSecretObfuscator`；
  3. `dc_domain`（`src/domain/`）：纯 C++17 标准库实现的 `CardTextPolicy`、`CycleCalculator`、`CardBatchValidator`、`CuratorPipeline`、`DailyCardService`（含 `ISettingsService` / `IPromptService` / `IHistoryService` 门面或正交服务实现）；
  4. `dc_persistence`（`src/persistence/`）：`DatabaseManager`、`SqliteCardRepository`（含 `consumeFrontCardAtomic` 单事务实现）、`SqliteCheckInRepository`、`SqliteConfigRepository`、`SqliteShellPreferencesStore`、`JsonSeedCardLoader`、`FilePromptTemplateStore`；
  5. `dc_gateway`（`src/gateway/`）：`CompositeWebSearchEngine`、`LexborContentExtractor`、`AnthropicLlmClient`（强制 HTTPS + 禁重定向 + Tool-Use 强 Schema）；
  6. `dc_presentation`（`src/presentation/`）：`ViewModelSerializer`、`JsonIpcRouter`（含 `SurfaceRpcSession` 异步取消与生命周期守卫）、`ShellCoordinator`（含 `domainRevision` 过滤与单调递增 `stateVersion` 合成）；
  7. `web-ui` 协议对齐：补充 `ShellSnapshot.stateVersion` 单调守卫并对齐种子与默认 Prompt 文案。
- **不包含范围（留待 L7 Linux 宿主与组装根阶段）**：
  - `src/platform/linux_x11/`（GTK3 / WebKit2GTK / Ayatana AppIndicator3 原生图形适配）与 `src/app/main.cpp` 顶层桌面二进制；本阶段通过 CMake 选项 `DAILYCARD_BUILD_LINUX_DESKTOP=OFF`（默认构建全部核心静态库与 `ctest` 测试套件）保持核心层 100% 独立编译与无头测试。

---

## 2. 分阶段实施步骤

### 阶段一：构建脚本与依赖锁定（`CMakeLists.txt` & `cmake/Dependencies.cmake`）
1. 优先探测本机已安装的系统库（`CURL::libcurl`、`SQLite::SQLite3`、`spdlog`、`nlohmann_json`、`Threads`），对本机未预装的纯 C/C++ 组件（`libcpr/cpr v1.10.5`、`lexbor v2.3.0`、`SRombauts/SQLiteCpp 3.3.1`、`googletest v1.14.0`）通过 `FetchContent` 固定 Git Tag 拉取构建。
2. 建立严格的编译期防腐边界：`dc_contracts` 与 `dc_domain` 不链接任何第三方库目标，从编译器层面杜绝三方头文件越界渗透。

### 阶段二：公开契约与通用设施层（`include/dailycard/` & `src/infra/`）
1. 实现 `common/result.hpp`（纯标准库 `std::variant`）、`common/cancel_token.hpp`（支持 `CancelToken::combine`）、`common/i_clock.hpp`。
2. 补齐 `domain/`、`ports/`、`pal/`、`presentation/` 全套纯虚契约头文件。
3. 实现 `SystemClock`、`ThreadPoolScheduler`（含 `scheduleAfter` / `scheduleEvery` / `cancelTimer` / `shutdown`）、`SpdlogLogger`、`CprHttpClient`（支持进度回调取消与 `followRedirects=false`）及 `LocalSecretObfuscator`。
4. 编写 `tests/infra/` 单元测试。

### 阶段三：核心业务领域层（`src/domain/`）
1. 实现 `CardTextPolicy`（剥离 `` ` `` 与 `**` 后的合法 UTF-8 码点统计、标题 `1..60` 与正文 `50..200` 统一规则、指纹归一化）。
2. 实现 `CycleCalculator`（锚点日 `YYYY-MM-DD` 计算、公历闰年/跨月前推、重置时刻变更单调归属）。
3. 实现 `CardBatchValidator`（3×3 阶序、长度、双池/批内去重、按组 `TopicEvidenceBundle` 来源 URL 白名单校验）与 `CuratorPipeline`（逐主题独立取证，不足 3 组有效证据即中止整批）。
4. 实现 `DailyCardService`、`SettingsService`、`PromptService`、`HistoryService`（打通冷启动种子导入、原子消费、保存有效配置后自动低水位补货与 RAII 单飞锁释放）。
5. 编写 `tests/domain/` 单元测试。

### 阶段四：数据持久层与外部知识网关层（`src/persistence/` & `src/gateway/`）
1. 实现 SQLite WAL 连接与 v1 Schema 迁移、`SqliteCardRepository::consumeFrontCardAtomic` 单事务队首校验+消费+打卡、`SqliteCheckInRepository`、`SqliteConfigRepository`、`SqliteShellPreferencesStore`、`JsonSeedCardLoader`（直接校验真实 `resources/seed_cards.json`）、`FilePromptTemplateStore`。
2. 实现 `CompositeWebSearchEngine`（SearXNG JSON + DuckDuckGo HTML `uddg` 解码 + T1/T2 权威域名加权与黑名单剔除）、`LexborContentExtractor`（RAII 文档释放、噪声节点摘除、主内容区定位与 `` `code` `` 保真提取）、`AnthropicLlmClient`（强制 `https://`、`followRedirects=false`、端点归一化与 Tool-Use 协议解析）。
3. 编写 `tests/persistence/` 与 `tests/gateway/` 单元测试。

### 阶段五：表现桥接与多窗口编排层（`src/presentation/` & `web-ui/`）
1. 实现 `ViewModelSerializer`、`JsonIpcRouter`（19 个标准方法 + 2 个可选仿真调试钩子边界校验、`SurfaceRpcSession` 窗口级取消与存活检查）、`ShellCoordinator`（`domainRevision` 防倒退、单调递增 `stateVersion`、屏幕边缘防裁剪与翻转定位、500ms 拖拽防抖保存、托盘菜单与图标联动）。
2. 同步更新 `web-ui/src/contracts/ipc.ts`、`appStore.ts` 与 `mockTransport.ts` 中的 `stateVersion` 单调守卫。
3. 编写 `tests/presentation/` 单元测试。

---

## 3. 验收标准

1. **前端检查与构建通过**：`npm --prefix web-ui run typecheck && npm --prefix web-ui run build` 零错误通过。
2. **C++ 编译与防腐校验通过**：`cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo && cmake --build build -j` 零错误通过，且 `dc_domain` 与 `include/dailycard/` 经静态扫描确认零第三方头文件引入。
3. **全套自动化测试通过**：`ctest --test-dir build --output-on-failure` 覆盖 Infra、Domain、Persistence、Gateway、Presentation 五大测试集并 100% 通过。
