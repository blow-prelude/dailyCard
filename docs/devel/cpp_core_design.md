# DailyCard C++ 核心层模块设计总览索引

> [!NOTE]
> 为遵循《`AGENTS.md`》单一职责分层与 `docs/devel/YYYY-MM-DD-design-主题.md` 文档组织规范，C++ 核心层设计按纵向架构层级拆解为 **5 份正交的模块详细设计文档**，并配套落地实现计划 [2026-11-27-plan-cpp-core.md](./2026-11-27-plan-cpp-core.md)。本文件作为全局导航与模块依赖索引保留。

---

## 一、C++ 分册设计文档导航

| 分层归属 | 模块主题 | 设计文档链接 | 核心内容摘要 |
| :--- | :--- | :--- | :--- |
| **Common & L6 Infra** | 公共基础契约与通用设施 | [2026-11-27-design-common-and-infra.md](./2026-11-27-design-common-and-infra.md) | 零三方头文件的标准库 `Result<T>` / `ErrorCode`、可组合 `CancelToken`、`IClock`、`IHttpClient`（`cpr` 禁重定向支持）、`ILogger`（`spdlog`）与定时线程池 |
| **L3 Domain** | 核心业务领域层 | [2026-11-27-design-domain-core.md](./2026-11-27-design-domain-core.md) | 纯领域 `DomainSnapshot`（剥离窗口像素状态）、同口径标题（`≤60`）与正文（`50~200`）度量、锚点日 `YYYY-MM-DD` 打卡周期状态机、保存配置自动补货与逐主题网页证据绑定管线 |
| **L4 Persistence** | 数据持久层 | [2026-11-27-design-persistence.md](./2026-11-27-design-persistence.md) | SQLite WAL 互斥会话、`consumeFrontCardAtomic`（队首身份核验 + 消费 + 打卡周期单事务原子提交）、`SqliteShellPreferencesStore` 像素偏好隔离与种子卡同口径加载 |
| **L5 Gateway** | 外部知识与模型网关层 | [2026-11-27-design-knowledge-gateway.md](./2026-11-27-design-knowledge-gateway.md) | DuckDuckGo HTML + SearXNG 检索与权威加权、`lexbor` HTML5 降噪提取、Anthropic **强制 HTTPS + 禁重定向**凭据保护与按组证据 Tool-Use 合成 |
| **L2 Presentation** | 表现桥接与多窗口编排层 | [2026-11-27-design-presentation-bridge.md](./2026-11-27-design-presentation-bridge.md) | 19 项 JSON-RPC 边界校验、主线程单调递增 `stateVersion` 快照串行化、窗口关闭 `SurfaceRpcSession` 异步取消与实例核验、边缘避让与系统托盘联动 |

### 关联外围与实施文档
- **C++ 核心层实现计划**：[2026-11-27-plan-cpp-core.md](./2026-11-27-plan-cpp-core.md)
- **L1 前端视图渲染层设计**：[frontend_design.md](./frontend_design.md)
- **L6 PAL 桌面宿主契约与 L7 Linux 原生适配设计**：[linux_platform_design.md](./linux_platform_design.md)
- **项目级基准文档**：[product_design.md](../product_design.md)、[architecture_design.md](../architecture_design.md)

---

## 二、CMake 编译目标与依赖拓扑全图

各模块独立编译为静态库，严格通过 `dc_contracts`（零三方头文件的公开纯虚接口与纯值结构体）解耦，最终仅在组装根 `dailycard_app`（`src/app/main.cpp`）中完成具象依赖注入装配：

```mermaid
flowchart TD
    Contracts["dc_contracts (INTERFACE)\ninclude/dailycard/{common,domain,ports,pal,presentation}\n[零第三方头文件]"]

    Domain["dc_domain (STATIC)\nsrc/domain/\n[纯 C++17 标准库]"]
    Persist["dc_persistence (STATIC)\nsrc/persistence/"]
    Gateway["dc_gateway (STATIC)\nsrc/gateway/"]
    Present["dc_presentation (STATIC)\nsrc/presentation/"]
    Infra["dc_infra (STATIC)\nsrc/infra/"]
    PlatLinux["dc_platform_linux (STATIC)\nsrc/platform/linux_x11/"]

    App["dailycard_app (EXECUTABLE)\nsrc/app/main.cpp (Composition Root)"]

    Domain --> Contracts
    Persist --> Contracts
    Gateway --> Contracts
    Present --> Contracts
    Infra --> Contracts
    PlatLinux --> Contracts

    App --> Present
    App --> Domain
    App --> Persist
    App --> Gateway
    App --> Infra
    App --> PlatLinux
```

---

## 三、设计评审闭环台账（2026-11-27）

全部 10 条评审意见（7 条 P1、3 条 P2）已完成架构对齐与文档修订闭环：

| 优先级 | 评审项 | 状态 | 闭环方案摘要与归属章节 |
| :--- | :--- | :--- | :--- |
| P1 | 统一结果类型与公开头文件约束 | **已闭环** | `common/result.hpp` 改用纯 C++17 标准库 `std::variant` 实现 `Result<T>` / `VoidResult`，`dc_contracts` 与 `dc_domain` 彻底零三方库头文件依赖（见 [Common §2.1](./2026-11-27-design-common-and-infra.md#21-统一结果类型与错误域commonresulthpp)） |
| P1 | 队首消费与打卡登记的事务边界 | **已闭环** | `ICardRepository::consumeFrontCardAtomic` 在单个 SQLite 事务内校验实际队首 ID、更新卡片状态并按动作幂等写入 `checkin_cycles`（见 [Persistence §3.2](./2026-11-27-design-persistence.md#32-sqlitecardrepository-核心原子事务-sql-设计)） |
| P1 | 后台快照与 RPC 响应的应用顺序 | **已闭环** | L3 输出递增 `domainRevision` 过滤乱序后台事件，L2 主线程串行递增 `stateVersion`，L1 `AppStore` 丢弃低版本旧快照（见 [Presentation §3.1](./2026-11-27-design-presentation-bridge.md#31-后台快照与-rpc-响应的单调串行化规则)） |
| P1 | 保存有效配置后的低水位补货 | **已闭环** | `saveSettings` 与补货成功收尾均纳入 `maybeTriggerReplenish` 检查；RAII 守卫保证失败/取消必释放单飞锁，空槽入库后自动恢复队首卡（见 [Domain §5.2](./2026-11-27-design-domain-core.md#52-动作变迁与全闭环低水位补货状态机)） |
| P1 | 每组生成卡片与网页证据的关联 | **已闭环** | 引入 `TopicEvidenceBundle` 逐主题独立取证（不足 3 组有效证据则中止整批），`CardBatchValidator` 强制校验每张卡 `sourceUrl` 属于本组已提取文档白名单（见 [Domain §5.3](./2026-11-27-design-domain-core.md#53-curatorpipeline-逐主题取证与-cardbatchvalidator-来源白名单硬校验)） |
| P1 | 模型 API Key 的传输约束 | **已闭环** | 带凭据的 `LlmConfig::baseUrl` 强制要求 `https://`，且 `AnthropicLlmClient` 显式设 `followRedirects = false` 严禁重定向转发凭据（见 [Gateway §4.1](./2026-11-27-design-knowledge-gateway.md#41-凭据安全传输约束https-强制与禁重定向)） |
| P1 | 设置窗口关闭后的异步回复 | **已闭环** | L2 `SurfaceRpcSession` 在关窗时立即触发局部 `CancelSource` 并在主线程投递前核验原表面会话存活，配合 PAL `weak_ptr` 双重兜底（见 [Presentation §3.2](./2026-11-27-design-presentation-bridge.md#32-设置窗口关闭后的异步回复取消与生命周期守卫)） |
| P2 | 标题长度与种子卡校验规则 | **已闭环** | 统一剥离行内格式符后按 UTF-8 码点统计，标题上限统一为 `60` 码点、正文为 `50~200` 码点，种子加载与在线合成复用同一规则（见 [Domain §2.2](./2026-11-27-design-domain-core.md#22-统一标题与正文计数规则种子卡加载与在线合成同口径)） |
| P2 | 窗口状态与像素坐标的层级归属 | **已闭环** | L3 移除窗口显隐接口与像素偏移字段；窗口状态由 L2 `ShellCoordinator` 持有，像素偏移与托盘偏好经 `IShellPreferencesStore` 直接由 L4 持久化（见 [Domain §2.1](./2026-11-27-design-domain-core.md#21-纯领域状态与窗口状态物理分离)） |
| P2 | 修改重置时间后已打卡周期的归属 | **已闭环** | `cycleId` 采用锚点日期 `YYYY-MM-DD`，已打卡日不因同日时分微调或后移而回退/重复唤醒，跨锚点日前进即时生效（见 [Domain §5.1](./2026-11-27-design-domain-core.md#51-锚点日打卡周期计算器与修改重置时间的归属规则cyclecalculator)） |
