# DailyCard C++ 核心层模块设计总览索引

> [!NOTE]
> 为遵循《`AGENTS.md`》单一职责分层与 `docs/devel/YYYY-MM-DD-design-主题.md` 文档组织规范，原 C++ 核心层设计已按纵向架构层级拆解为 **5 份正交的模块详细设计文档**。本文件作为全局导航与模块依赖索引保留。

---

## 一、C++ 分册设计文档导航

| 分层归属 | 模块主题 | 设计文档链接 | 核心内容摘要 |
| :--- | :--- | :--- | :--- |
| **Common & L6 Infra** | 公共基础契约与通用设施 | [2026-11-27-design-common-and-infra.md](./2026-11-27-design-common-and-infra.md) | `Result<T>` / `ErrorCode` 统一无异常错误域、`CancelToken`、`IClock`、`IHttpClient`（`cpr` 封装）、`ILogger`（`spdlog`）与线程池定时调度器 |
| **L3 Domain** | 核心业务领域层 | [2026-11-27-design-domain-core.md](./2026-11-27-design-domain-core.md) | 纯值实体与不变量、四组应用服务接口、领域仓储与网关端口（Ports）、`13:30` 逻辑打卡周期状态机、`≥9` 双水位缓冲池与 `CuratorPipeline`（含 ≤200 字硬校验） |
| **L4 Persistence** | 数据持久层 | [2026-11-27-design-persistence.md](./2026-11-27-design-persistence.md) | SQLite WAL 连接管理、单表队列/历史状态机 Schema 与部分索引、原子事务 SQL、种子卡校验加载与 Prompt 模板文件存取 |
| **L5 Gateway** | 外部知识与模型网关层 | [2026-11-27-design-knowledge-gateway.md](./2026-11-27-design-knowledge-gateway.md) | 免 Key DuckDuckGo HTML + 可选 SearXNG 检索与权威站点加权、基于 `lexbor` 的 HTML5 降噪正文提取、Anthropic Tool-Use 强 Schema 协议适配 |
| **L2 Presentation** | 表现桥接与多窗口编排层 | [2026-11-27-design-presentation-bridge.md](./2026-11-27-design-presentation-bridge.md) | L1↔L2 19 项 JSON-RPC 路由与入参边界校验、同步/后台异步分流、三表面（胶囊/卡片/设置）边缘避让几何算法及系统托盘状态联动 |

### 关联外围设计文档
- **L1 前端视图渲染层设计**：[frontend_design.md](./frontend_design.md)
- **L6 PAL 桌面宿主契约与 L7 Linux 原生适配设计**：[linux_platform_design.md](./linux_platform_design.md)
- **项目级基准文档**：[product_design.md](../product_design.md)、[architecture_design.md](../architecture_design.md)

---

## 二、CMake 编译目标与依赖拓扑全图

各模块独立编译为静态库，严格通过 `dc_contracts`（公开纯虚接口与纯值结构体）解耦，最终仅在组装根 `dailycard_app`（`src/app/main.cpp`）中完成具象依赖注入装配：

```mermaid
flowchart TD
    Contracts["dc_contracts (INTERFACE)\ninclude/dailycard/{common,domain,ports,pal,presentation}"]

    Domain["dc_domain (STATIC)\nsrc/domain/"]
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

## 三、设计评审（2026-11-27）

共 10 条待处理意见。P1 共 7 条，建议在 C++ 实现前解决。P2 共 3 条，需补齐设计契约。

| 优先级 | 评审意见 |
| :--- | :--- |
| P1 | [统一结果类型与公开头文件约束](./2026-11-27-design-common-and-infra.md#review-result-contract) |
| P1 | [队首消费与打卡登记的事务边界](./2026-11-27-design-persistence.md#review-check-in-transaction) |
| P1 | [后台快照与 RPC 响应的应用顺序](./2026-11-27-design-presentation-bridge.md#review-snapshot-order) |
| P1 | [保存有效配置后的低水位补货](./2026-11-27-design-domain-core.md#review-replenish-after-config) |
| P1 | [每组生成卡片与网页证据的关联](./2026-11-27-design-domain-core.md#review-topic-evidence) |
| P1 | [模型 API Key 的传输约束](./2026-11-27-design-knowledge-gateway.md#review-api-key-transport) |
| P1 | [设置窗口关闭后的异步回复](./2026-11-27-design-presentation-bridge.md#review-async-reply-lifetime) |
| P2 | [标题长度与种子卡校验规则](./2026-11-27-design-domain-core.md#review-seed-title-limit) |
| P2 | [窗口状态与像素坐标的层级归属](./2026-11-27-design-domain-core.md#review-shell-state-ownership) |
| P2 | [修改重置时间后已打卡周期的归属](./2026-11-27-design-domain-core.md#review-reset-time-change) |
