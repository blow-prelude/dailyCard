# 数据持久层设计方案（L4 Persistence）

## 1. 模块定位与职责边界

本模块对应架构分层中的 **L4 数据持久层**（`src/persistence/`），负责履行 `include/dailycard/ports/` 中定义的全部持久化契约（包括领域仓储与 L2 界面显示偏好存储）。

| 组件类名 | 实现接口 | 单一职责边界 | 严禁越界行为 |
| :--- | :--- | :--- | :--- |
| `DatabaseManager` | 内部组件 | 打开 SQLite 连接、启用 WAL 与外键约束、执行幂等 Schema 迁移、提供互斥会话锁 | 不对外暴露 `SQLite::Database&` 给 L4 以外的模块 |
| `SqliteCardRepository` | `ports::ICardRepository` | 卡片缓冲队列出列、**队首校验+卡片消费+打卡周期登记原子事务**、3×3 批量事务追加、历史检索与指纹导出 | 严禁判断水位是否 `< 9` 或自行触发补货任务 |
| `SqliteCheckInRepository`| `ports::ICheckInRepository`| 读写锚点日期 `cycleId`（`YYYY-MM-DD`）打卡记录、累计打卡周期数、最近打卡周期与上次观测活跃周期 | 严禁掺杂 `13:30` 时间切分计算 |
| `SqliteConfigRepository` | `ports::IConfigRepository` | 持久化纯领域设置 `domain::AppSettings`（配合 `ISecretObfuscator` 混淆存取 API Key） | 严禁混入窗口像素坐标；严禁硬编码系统目录路径 |
| `SqliteShellPreferencesStore` | `ports::IShellPreferencesStore` | 为 L2 `ShellCoordinator` 持久化胶囊窗口边缘像素偏移与托盘收纳显示偏好 | 严禁污染 L3 领域实体与服务契约 |
| `FilePromptTemplateStore`| `ports::IPromptStore` | 读取内置默认 Prompt 模板文件与用户自定义覆盖文件 | 严禁拼接已学去重指纹列表（属于 L3 组装职责） |
| `JsonSeedCardLoader` | `ports::ISeedCardLoader` | 读取 `resources/seed_cards.json`，复用统一卡片字数与标题校验规则构造种子卡组 | 严禁直接写库（由 L3 在冷启动判定后编排入库） |

---

## 2. 数据库连接、并发模型与异常边界收敛

### 2.1 连接配置与线程同步
- **存储路径**：`<IPlatformPaths::dataDir()>/dailycard.db`（支持传入 `":memory:"` 供单元测试隔离运行）。
- **连接初始化 PRAGMA**：
  ```sql
  PRAGMA journal_mode = WAL;
  PRAGMA synchronous = NORMAL;
  PRAGMA foreign_keys = ON;
  PRAGMA busy_timeout = 3000;
  ```
- **并发访问模型**：由于桌面应用主线程（点击打卡/换卡）与后台策展线程（低频批量追加 9 张卡）可能并发访问仓储，`DatabaseManager` 内部封装单把 `std::mutex` 序列化 `SQLite::Database` 会话访问（单次本地事务耗时 `< 1ms`，彻底杜绝多线程共享同一 `sqlite3*` 句柄隐患）。

### 2.2 反序列化与异常边界校验
- **异常拦截**：所有 `SQLite::Exception`、`std::filesystem::filesystem_error`、`nlohmann::json::exception` 均在 L4 公开虚函数边界处统一捕获并转换为 `fail(ErrorCode::StorageIoError, ...)` 或 `fail(ErrorCode::SeedDataCorrupted, ...)`，绝不向上穿透。
- **反序列化统一校验**：从磁盘 JSON 或键值表读出配置及种子卡时，在入口处校验必填键、枚举合法值以及与在线入库完全一致的标题（`1..60` 码点）与正文（`50..200` 可见码点）规则。

---

## 3. SQLite Schema 与核心原子事务设计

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
    char_count      INTEGER NOT NULL CHECK(char_count BETWEEN 50 AND 200),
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

-- 4. 逻辑打卡周期流水表（cycle_id 为锚点日期 YYYY-MM-DD）
CREATE TABLE IF NOT EXISTS checkin_cycles (
    cycle_id        TEXT PRIMARY KEY,
    checked_in_at   TEXT NOT NULL
);

-- 5. 应用配置与壳层偏好键值表
CREATE TABLE IF NOT EXISTS app_kv_settings (
    key             TEXT PRIMARY KEY,
    value           TEXT NOT NULL,
    updated_at      TEXT NOT NULL
);
```

---

### 3.2 `SqliteCardRepository` 核心原子事务 SQL 设计

1. **查看队首待推送卡片（`peekFrontCard`）**：
   ```sql
   SELECT id, group_id, domain, step_index, step_total, title, body, char_count, topic_key, source_url
   FROM cards
   WHERE status = 'buffered'
   ORDER BY queue_order ASC
   LIMIT 1;
   ```

2. **原子消费队首卡片并按需登记打卡周期（`consumeFrontCardAtomic`）**：
   针对「队首严格匹配校验」与「卡片消费 + 打卡周期登记原子性」要求，在**单个互斥锁与单个 `SQLite::Transaction` 事务内**依次执行三步：
   - **Step 1（严格队首身份核验）**：
     查询当前实际队首卡片 `SELECT id FROM cards WHERE status = 'buffered' ORDER BY queue_order ASC LIMIT 1`：
     - 若队列为空 → 回滚并返回 `fail(ErrorCode::NotFound, "SqliteCardRepository", "Buffer queue is empty")`；
     - 若 `actualFrontId != spec.expectedCardId`（例如传入了队列第 2 张卡片或已消费卡片的 ID） → 回滚并返回 `fail(ErrorCode::InvalidArgument, "SqliteCardRepository", "Card ID does not match front of queue")`。
   - **Step 2（更新该队首卡状态）**：
     ```sql
     UPDATE cards
     SET status = :status,
         consumed_at = :consumed_at,
         consumed_cycle = :cycle_id
     WHERE id = :id AND status = 'buffered';
     ```
   - **Step 3（按动作在同一事务内幂等登记打卡周期）**：
     当 `spec.recordCycleCheckIn == true`（对应 `再来一个` 与 `打卡` 动作）时，在同一事务内执行：
     ```sql
     INSERT OR IGNORE INTO checkin_cycles(cycle_id, checked_in_at)
     VALUES (:cycle_id, :consumed_at);
     ```
   - **Step 4（一次性提交 `tx.commit()`）**：若任意步骤出错则事务整体自动回滚，杜绝“卡片已被消费进入历史、但当日打卡未登记”的半成功脏状态。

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

## 4. 领域配置、壳层偏好、种子卡与 Prompt 存储设计

### 4.1 `SqliteConfigRepository` 与 `SqliteShellPreferencesStore` 职责分离
- **`SqliteConfigRepository`（服务于 L3 `ISettingsService`）**：
  - 构造器显式注入 `std::shared_ptr<DatabaseManager>`、`std::shared_ptr<pal::ISecretObfuscator>` 与 `std::shared_ptr<IClock>`；
  - 仅持久化纯业务配置键：
    - `llm.base_url`、`llm.api_key_cipher`（经 `ISecretObfuscator::protect` 混淆后落库）、`llm.model`
    - `search.searxng_base_url`
    - `schedule.daily_reset_time`（缺省 `"13:30"`）
    - `ui.theme`（`"light"` | `"dark"` | `"system"`）
- **`SqliteShellPreferencesStore`（服务于 L2 `ShellCoordinator`）**：
  - 实现 `ports::IShellPreferencesStore` 接口，专职持久化桌面壳层显示偏好键：
    - `shell.pill_offset_right`（缺省 `24`）、`shell.pill_offset_top`（缺省 `48`）
    - `shell.minimized_to_tray`（缺省 `false`）
  - 由此确保窗口像素坐标与托盘收纳状态仅在 L2 ↔ L4 间流转，彻底不污染 L3 核心领域层。

### 4.2 `JsonSeedCardLoader`（冷启动种子加载与同口径校验）
- 读取 `<IPlatformPaths::resourceDir()>/seed_cards.json`；
- 使用 `nlohmann/json` 解析并调用 `domain::CardTextMeasurer` 与统一单卡规则执行边界校验：
  - 验证非空组列表，每组恰好 3 张卡片且 `stepIndex` 严格为 `1, 2, 3`；
  - 若 JSON 未显式声明 `topicKey`，由确定性规则 `<groupId>.step<stepIndex>` 生成唯一语义指纹；
  - **与在线入库共享同一长度口径**：剥离行内 `` ` `` 与 `**` 格式符并去除首尾空白后，按 UTF-8 码点统计，要求 `1 <= titleCodePoints <= 60` 且 `50 <= bodyCodePoints <= 200`，不满足即返回 `ErrorCode::SeedDataCorrupted`。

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
- **单元测试覆盖**（使用临时目录与 SQLite `:memory:` 实例）：
  - 验证建表幂等性、空库装载真实 `resources/seed_cards.json`（9 张种子卡）后 `peekFrontCard` 顺序严格按 `组1(1->2->3) -> 组2(1->2->3)` 出列；
  - 验证 `consumeFrontCardAtomic`：传入非队首（如第 2 张待推卡）ID 被拒绝且不改库；打卡消费在同一事务内原子更新卡片与 `checkin_cycles`；
  - 验证消费卡片后 `restoreCardToFront` 能准确将该卡插回当前队首；
  - 验证 `SqliteConfigRepository` 密钥加解密往返与 `SqliteShellPreferencesStore` 像素偏移存取隔离。
