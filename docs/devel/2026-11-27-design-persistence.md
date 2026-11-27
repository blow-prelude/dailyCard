# 数据持久层设计方案（L4 Persistence）

## 1. 模块定位与职责边界

本模块对应架构分层中的 **L4 数据持久层**（`src/persistence/`），负责履行 L3 领域层在 `include/dailycard/ports/i_repositories.hpp` 中定义的全部持久化端口契约。

| 组件类名 | 实现接口 | 单一职责边界 | 严禁越界行为 |
| :--- | :--- | :--- | :--- |
| `DatabaseManager` | 内部组件 | 打开 SQLite 连接、启用 WAL 与外键约束、执行幂等 Schema 迁移 | 不对外暴露 `SQLite::Database&` 给 L4 以外的模块 |
| `SqliteCardRepository` | `ports::ICardRepository` | 卡片缓冲队列出列、状态原子流转、3×3 批量事务追加、历史检索与指纹导出 | 严禁判断水位是否 `< 9` 或自行触发补货任务 |
| `SqliteCheckInRepository`| `ports::ICheckInRepository`| 读写 `CycleId` 打卡记录与上次观测到的活跃周期标识 | 严禁掺杂 `13:30` 时间切分计算 |
| `SqliteConfigRepository` | `ports::IConfigRepository` | 持久化 `AppSettings`（配合 `ISecretObfuscator` 混淆存取 API Key） | 严禁硬编码系统目录路径（统一通过 `IPlatformPaths` 注入） |
| `FilePromptTemplateStore`| `ports::IPromptStore` | 读取内置默认 Prompt 模板文件与用户自定义覆盖文件 | 严禁拼接已学去重指纹列表（属于 L3 组装职责） |
| `JsonSeedCardLoader` | `ports::ISeedCardLoader` | 读取并校验 `resources/seed_cards.json` 内置中高难度标杆种子卡 | 严禁直接写库（由 L3 在冷启动判定后编排入库） |

---

## 2. 数据库连接、并发模型与异常边界收敛

### 2.1 连接配置与线程同步
- **存储路径**：`<IPlatformPaths::dataDir()>/dailycard.db`。
- **连接初始化 PRAGMA**：
  ```sql
  PRAGMA journal_mode = WAL;
  PRAGMA synchronous = NORMAL;
  PRAGMA foreign_keys = ON;
  PRAGMA busy_timeout = 3000;
  ```
- **并发访问模型**：由于桌面应用主线程（快速点击打卡/换卡）与后台策展线程（低频批量追加 9 张卡）可能并发访问仓储，`DatabaseManager` 内部封装单把 `std::mutex` 序列化 `SQLite::Database` 会话访问（单次本地事务耗时 `< 1ms`，设计最简洁且彻底杜绝多线程共享同一 `sqlite3*` 句柄隐患）。

### 2.2 反序列化与异常边界校验
- **异常拦截**：所有 `SQLite::Exception`、`std::filesystem::filesystem_error`、`nlohmann::json::exception` 均在 L4 公开虚函数边界处统一捕获并转换为 `fail(ErrorCode::StorageIoError, ...)` 或 `fail(ErrorCode::SeedDataCorrupted, ...)`，绝不向上穿透。
- **反序列化校验**：从磁盘 JSON 或键值表读出配置及种子卡时，在入口处校验必填键、枚举合法值与字数范围；进入领域对象后满足 L3 不变量要求。

---

## 3. SQLite Schema 与核心 SQL 语句设计

### 3.1 表结构 DDL（Schema v1）

```sql
-- 1. 版本迁移记录表
CREATE TABLE IF NOT EXISTS schema_migrations (
    version         INTEGER PRIMARY KEY,
    applied_at      TEXT NOT NULL
);

-- 2. 3x3 递进组元数据表
CREATE TABLE IF NOT EXISTS card_groups (
    group_id        TEXT PRIMARY KEY,
    domain          TEXT NOT NULL,
    created_at      TEXT NOT NULL
);

-- 3. 卡片统一状态表（单表承载缓冲队列与消费历史，避免跨表搬移与指纹分裂）
CREATE TABLE IF NOT EXISTS cards (
    id              TEXT PRIMARY KEY,
    group_id        TEXT NOT NULL REFERENCES card_groups(group_id) ON DELETE CASCADE,
    domain          TEXT NOT NULL,
    step_index      INTEGER NOT NULL CHECK(step_index BETWEEN 1 AND 3),
    step_total      INTEGER NOT NULL DEFAULT 3 CHECK(step_total = 3),
    title           TEXT NOT NULL,
    body            TEXT NOT NULL,
    char_count      INTEGER NOT NULL CHECK(char_count BETWEEN 1 AND 200),
    topic_key       TEXT NOT NULL,
    source_url      TEXT NOT NULL DEFAULT '',
    status          TEXT NOT NULL DEFAULT 'buffered'
                        CHECK(status IN ('buffered', 'checked_in', 'marked_known')),
    queue_order     INTEGER NOT NULL,
    consumed_at     TEXT,
    consumed_cycle  TEXT
);

-- 针对队首 O(1) 读取与计数的部分索引
CREATE INDEX IF NOT EXISTS idx_cards_buffered_order
    ON cards(queue_order ASC) WHERE status = 'buffered';

-- 针对历史足迹时间倒序查询的部分索引
CREATE INDEX IF NOT EXISTS idx_cards_consumed_time
    ON cards(consumed_at DESC) WHERE status != 'buffered';

-- 针对主题去重扫描的索引
CREATE INDEX IF NOT EXISTS idx_cards_topic_key
    ON cards(topic_key);

-- 4. 逻辑打卡周期流水表
CREATE TABLE IF NOT EXISTS checkin_cycles (
    cycle_id        TEXT PRIMARY KEY,
    checked_in_at   TEXT NOT NULL
);

-- 5. 应用配置与运行元数据键值表
CREATE TABLE IF NOT EXISTS app_kv_settings (
    key             TEXT PRIMARY KEY,
    value           TEXT NOT NULL,
    updated_at      TEXT NOT NULL
);
```

---

### 3.2 `SqliteCardRepository` 核心事务 SQL 设计

1. **查看队首待推送卡片（`peekFrontCard`）**：
   ```sql
   SELECT id, group_id, domain, step_index, step_total, title, body, char_count, topic_key, source_url
   FROM cards
   WHERE status = 'buffered'
   ORDER BY queue_order ASC
   LIMIT 1;
   ```

2. **消费队首卡片（`consumeFrontCard`）**：
   - 校验目标 `cardId` 处于 `status = 'buffered'`，若受影响行数为 `0` 则返回 `ErrorCode::NotFound`：
   ```sql
   UPDATE cards
   SET status = :status,
       consumed_at = :consumed_at,
       consumed_cycle = :cycle_id
   WHERE id = :id AND status = 'buffered';
   ```

   <a id="review-check-in-transaction"></a>

   > **评审意见（P1，待处理）｜队首消费与打卡登记的事务边界**
   >
   > L3 将消费卡片和登记打卡拆成两个仓储调用，端口没有承诺一次提交。若先消费并提交，随后周期登记失败，历史会留下已消费卡片，但当天仍未打卡。另用内存 SQLite 执行上面的 SQL，确认传入第二张待推卡的 ID 也会更新一行。请提供一个原子仓储操作，在同一事务内校验实际队首、消费卡片，并按动作幂等登记打卡周期。[领域仓储与打卡流程](./2026-11-27-design-domain-core.md)

3. **误触恢复至缓冲槽队首（`restoreCardToFront`）**：
   - 在单个 `SQLite::Transaction` 内将该卡恢复为 `'buffered'`，并赋比当前最小 `queue_order` 更小的值以排在队首：
   ```sql
   UPDATE cards
   SET status = 'buffered',
       queue_order = (SELECT COALESCE(MIN(queue_order), 1) - 1 FROM cards WHERE status = 'buffered'),
       consumed_at = NULL,
       consumed_cycle = NULL
   WHERE id = :id AND status != 'buffered';
   ```

4. **批量追加 3×3 递进卡片组（`appendCardGroups`）**：
   - 开启单个 `SQLite::Transaction`：
   - 查询当前最大排序号 `baseOrder = SELECT COALESCE(MAX(queue_order), 0) FROM cards`；
   - 依次插入 `card_groups` 与每组按 `stepIndex 1 -> 2 -> 3` 排列的 `cards`（`queue_order = ++baseOrder`），任一约束违例自动回滚整批 9 张卡。

5. **导出全量去重指纹（`listAllTopicFingerprints`）**：
   ```sql
   SELECT domain, topic_key, title
   FROM cards
   ORDER BY rowid ASC;
   ```
   *(注：由于 `cards` 表同时包含 `buffered`、`checked_in` 与 `marked_known` 三种状态的记录，单次扫描即可完整覆盖「历史已学 + 当前槽内待推」双池去重需求。)*

---

## 4. 配置、种子卡与 Prompt 存储设计

### 4.1 `SqliteConfigRepository` 键值映射与密钥保护
通过构造器显式注入 `std::shared_ptr<DatabaseManager>` 与 `std::shared_ptr<pal::ISecretObfuscator>`：
- 存储键名约定：
  - `llm.base_url`、`llm.api_key_cipher`（经 `ISecretObfuscator::protect` 处理后落库）、`llm.model`
  - `search.searxng_base_url`
  - `schedule.daily_reset_time`（缺省 `"13:30"`）
  - `ui.theme`（`"light"` | `"dark"` | `"system"`）
  - `ui.pill_offset_right`、`ui.pill_offset_top`

### 4.2 `JsonSeedCardLoader`（冷启动种子加载）
- 读取 `<IPlatformPaths::resourceDir()>/seed_cards.json`（与前端共享同一资源文件）；
- 使用 `nlohmann/json` 解析并在边界执行结构校验：
  - 验证每组包含 3 张卡片且 `stepIndex` 为 `1, 2, 3`；
  - 若 JSON 未显式声明 `topicKey`，由确定性规则 `<groupId>.step<stepIndex>` 生成唯一语义指纹；
  - 计算剥离 `` ` `` 与 `**` 后的 UTF-8 可见码点数填充 `charCount` 并校验 `<= 200`。

### 4.3 `FilePromptTemplateStore`（抓取提示词存取）
- **内置只读模板**：`<IPlatformPaths::resourceDir()>/prompts/default_curator.md`；
- **用户自定义覆盖文件**：`<IPlatformPaths::configDir()>/custom_curator.md`；
- **读取逻辑**：若 `custom_curator.md` 存在且非空，返回 `{content, isCustom = true}`；否则读取内置模板返回 `{content, isCustom = false}`。
- **恢复默认**：若 `custom_curator.md` 存在则调用 `std::filesystem::remove` 删除，随即返回内置默认模板。

---

## 5. CMake 模块边界与单元测试要点

- **CMake 目标**：`dc_persistence`（`STATIC` 库）
  - `PUBLIC` 依赖：`dc_contracts`
  - `PRIVATE` 依赖：`SQLiteCpp`、`SQLite::SQLite3`、`nlohmann_json::nlohmann_json`
- **单元测试覆盖**（使用临时目录或 SQLite `:memory:` 实例）：
  - 验证建表幂等性、空库装载 9 张种子卡后 `peekFrontCard` 顺序严格按 `组1(1->2->3) -> 组2(1->2->3)` 出列；
  - 验证消费卡片后 `restoreCardToFront` 能准确将该卡插回当前队首；
  - 验证 `char_count > 200` 或非法 `step_index` 触发数据库 `CHECK` 约束时事务整体回滚并返回 `StorageIoError`。
