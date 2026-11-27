# DailyCard 前端设计方案（L1 视图渲染层）

## 一、设计定位与架构边界

本方案对应《整体技术架构设计方案》中的 **L1 视图渲染层（`web-ui/`）**，运行于跨平台轻量级 WebView 容器（Linux 下为 `WebKit2GTK 4.1`，Windows 下为 `Edge WebView2`）内。

### 1. 核心职责边界
- **只做什么**：负责“简约慵懒风”视觉呈现、多窗口表面路由挂载、平滑微交互过渡动画、安全富文本微排版，以及将用户操作转化为标准 JSON-RPC 指令发送给 C++ L2 表现桥接层。
- **绝不做什么**：
  - 不硬编码任何打卡周期（如 `13:30` 跨界算法）或缓冲槽水位（`< 9`）判定逻辑；
  - 不从前端直接请求 Anthropic API、搜索引擎或外部网页（规避 CORS 限制与密钥暴露风险）；
  - 不直接读写本地文件系统或 SQLite 数据库。

### 2. 技术栈与产物形态
- **核心技术**：`TypeScript`（严格模式）+ `Tailwind CSS` + `Vite`（无 React/Vue 等运行时框架开销，首屏解析与渲染耗时 `< 10ms`）。
- **单包多表面架构（Single Bundle, Multi-Surface Routing）**：编译输出单一静态资源目录 `web-ui/dist/`（配置 `base: './'` 兼容本地协议与自定义 URI Scheme）。C++ L2 宿主创建不同窗口时，通过 URL Hash 加载对应视图表面：
  - `index.html#/pill` → 常驻桌面右上角悬浮胶囊窗
  - `index.html#/card` → 预热隐藏的知识卡片弹窗
  - `index.html#/settings` → 按需加载的设置与学习足迹窗口
  - `index.html#/workbench` → 独立浏览器开发联调工作台（非 WebView 宿主环境下默认入口）

---

## 二、前端内部分层与接口解耦

即便在轻量前端内部，同样贯彻**面向接口编程**与**职责分离**，使页面既能无缝对接 C++ `webview` 宿主，又能在纯浏览器环境下独立运行与验收：

```mermaid
flowchart LR
    Views["Views 视图组件层 (#/pill, #/card, #/settings, #/workbench)"]
    Store["AppStore 响应式状态容器 (单向数据流订阅)"]
    Port["IBridgeTransport 通信抽象接口"]
    Native["NativeWebViewTransport (对接 C++ window.dailycard_invoke)"]
    Mock["MockBridgeTransport (浏览器独立预览与联调仿真引擎)"]

    Views -- "派发意图 / 订阅快照" --> Store
    Store --> Port
    Native -. "WebView 环境自动装配" .-> Port
    Mock -. "纯浏览器环境自动降级" .-> Port
```

### 目录结构规范
```text
web-ui/
├── index.html                        # 统一入口 HTML (透明背景基线)
├── package.json                      # 极简构建依赖 (Vite + TypeScript + Tailwind)
├── tsconfig.json                     # TypeScript 严格模式配置
├── vite.config.ts                    # 相对路径打包与静态资源内联优化
└── src/
    ├── main.ts                       # 路由分发与主题/通信初始化入口
    ├── styles/
    │   └── theme.css                 # 慵懒风暖纸/静夜双主题 CSS 变量与微动效定义
    ├── contracts/
    │   └── ipc.ts                    # L1 <-> L2 严格对齐的 DTO 与 RPC 方法契约字典
    ├── bridge/
    │   ├── transport.ts              # IBridgeTransport 接口与环境自适应工厂
    │   ├── nativeTransport.ts        # 对接 webview/webview 双向 bind/eval 实现
    │   └── mockTransport.ts          # 内置 9 张标杆种子卡与状态机的浏览器仿真实现
    ├── store/
    │   └── appStore.ts               # 跨视图共享的轻量状态订阅中心
    ├── utils/
    │   ├── safeText.ts               # 零 innerHTML 的安全行内 `code` / **bold** DOM 渲染器
    │   └── dom.ts                    # 声明式轻量 DOM 构建辅助函数
    └── views/
        ├── pillView.ts               # #/pill 右上角悬浮窗视图
        ├── cardView.ts               # #/card 知识卡片弹窗视图
        ├── settingsView.ts           # #/settings 接口配置 / Prompt / 足迹与缓冲视图
        └── workbenchView.ts          # #/workbench 全景联调预览沙盘
```

---

## 三、“简约慵懒风”视觉设计系统（Design System）

整体美学围绕 **「桌角暖纸便签」** 展开：柔和哑光、低饱和暖调、充裕留白、克制动效。

### 1. 语义化色彩变量（双主题适配）

| 语义变量名 | 暖纸日间（`light` 默认） | 静夜暖炭（`dark`） | 视觉用途 |
| :--- | :--- | :--- | :--- |
| `--dc-paper` | `#FAF6EE` | `#24211E` | 知识卡片与面板主纸面底色 |
| `--dc-paper-subtle` | `#F2ECE1` | `#2E2A26` | 标签底色、设置侧栏、次级区块背景 |
| `--dc-border` | `#E4DAC8` | `#3D3731` | 卡片外框与分割细线（1px 柔和描边） |
| `--dc-ink` | `#2C2621` | `#EDE6DC` | 标题与正文主墨色（暖调深褐/柔白，久看不累） |
| `--dc-ink-muted` | `#7D7266` | `#9E9488` | 元信息、字数统计、次要按钮文字 |
| `--dc-accent` | `#8C5A3C` | `#C88D65` | 「打卡」主按钮、选中态与焦点高亮（焦糖陶土色） |
| `--dc-accent-fg` | `#FFFDF9` | `#1C1917` | 主按钮文字颜色 |
| `--dc-amber` | `#D9822B` | `#E59A46` | 未打卡呼吸圆点与后台静默补货微光 |
| `--dc-sage` | `#5B8A72` | `#6FA388` | 已打卡状态圆点与连通性成功提示 |
| `--dc-danger` | `#B8544B` | `#D9736A` | 接口连接异常或字数超限温和提示 |
| `--dc-code-bg` | `#EFE8DA` | `#342F2A` | 卡片正文内关键术语/API 行内代码底色 |

### 2. 透明窗口裁剪与安全阴影边距（关键工程细节）
在 X11（GNOME Mutter）与 Windows（DWM）无边框透明窗口中，超出 WebView 视口矩形的元素投影会被硬裁剪成直角黑边。为此：
- `html, body` 在 `#/pill` 与 `#/card` 路由下强制设为 `background: transparent; overflow: hidden;`；
- **`#/pill` 视口规格 `168×52 px`**：四周预留 `6px 8px` 透明投影羽化区，胶囊实体尺寸 `152×38 px`；
- **`#/card` 视口规格 `456×336 px`**：四周预留 `8px 10px` 透明投影羽化区，卡片实体宽度 `436 px`，确保 `200` 字以内正文在 `13.5px / 1.78 行高` 下**永不出现内部滚动条**。

### 3. 微交互与动效节拍
- **统一缓动函数**：`cubic-bezier(0.22, 1, 0.36, 1)`，呈现如纸张轻放桌面般的自然阻尼感。
- **悬浮窗静默降噪**：`checkedInToday === true` 时，胶囊应用 `opacity: 0.45; filter: saturate(0.65);`；鼠标移入时 `240ms` 恢复至 `opacity: 0.95; filter: saturate(1);` 并平滑展开右侧 `—` 收纳按钮。
- **拖拽与点击防误触**：在悬浮胶囊上按下指针移动距离 `< 4px` 视为点击（触发 `shell.toggleCard`），`≥ 4px` 切换为拖拽手势（调用 `shell.movePillBy` 实时同步系统窗口坐标）。
- **换卡过渡**：点击 `已学过` 或 `再来一个` 时，正文区域执行 `130ms` 轻柔上浮淡出，载入新卡后 `180ms` 淡入，保持视觉呼吸连贯。
- **安全微排版渲染**：卡片正文支持 `` `标识符` ``（渲染为圆角暖底色 `<code>`）与 `**重点**`（渲染为 `<strong>`），全部通过受控文本分词与 `document.createElement` 构造，彻底杜绝脚本注入。

---

## 四、四大页面视图详细设计

### 1. 悬浮胶囊视图（`#/pill`）
- **形态结构**：左起为 `8px` 状态圆点 + 状态短文案 + 悬停渐显的 `—` 最小化按钮。
- **四态映射**：
  1. `unchecked`（今日未打卡）：暖纸实心底色 + 琥珀微光圆点 + `今日待拾`；
  2. `checked_in`（今日已打卡）：`45%` 低不透明度变暗态 + 鼠尾草绿圆点 + `✓ 今日已打卡`；
  3. `unconfigured`（首次未配 Key 且无可用卡）：柔和灰琥珀点 + `⚙ 待配置`；
  4. `sync_error`（缓冲池为空且抓取失败）：提示 `⟳ 待同步`，点击展开卡片查看诊断与重试入口。

### 2. 知识卡片弹窗视图（`#/card`）
- **顶部元信息栏**：
  - 左侧：领域胶片标签（如 `C++ · 异常安全与移动`）+ 递进阶数微标（如 `递进 1/3`）；
  - 右侧：后台补货静默呼吸点（仅 `isReplenishing === true` 时显示微弱提示，不打断阅读）+ 精确字数徽章（如 `168 字`）+ `✕` 收起按钮（仅隐藏窗口，不消耗卡片）。支持键盘 `Escape` 一键收起。
- **核心阅读区**：
  - 标题：`15.5px` 半粗体追问句式，行高 `1.45`；
  - 正文：`13.5px` 常规体，行高 `1.78`，字数 `≤ 200` 字，行内术语微底色高亮。
- **底部操作栏**：
  - 左侧状态微提示：未打卡时显示 `今日待打卡`（附累计打卡天数微标）；已打卡加餐时显示 `✓ 今日已打卡 · 加餐阅读`；
  - 右侧严格固定三枚按钮：
    - `已学过`（幽灵文字按钮）：调用 `card.markKnown`；
    - `再来一个`（描边次级按钮）：调用 `card.nextWithCheckIn`；
    - `打卡` / 已打卡态下文案自动变为 `阅毕收起`（焦糖暖色主按钮）：调用 `card.checkInAndClose`，展示短暂打勾反馈后由宿主自动收起卡片并变暗悬浮窗。

### 3. 设置与学习足迹视图（`#/settings`）
采用左侧暖调极简导航（宽度 `176px`）+ 右侧内容面板（自适应填充）的双栏布局，划分为三个页签：
1. **接口与偏好（`config`）**：
   - **Anthropic 模型接口**：`Base URL`（默认 `https://api.anthropic.com`）、`API Key`（支持明密文切换 + 「测试连通性」按钮及实时延迟/错误反馈）、`Model`（如 `claude-sonnet-4-6`）；
   - **网页检索源**：展示默认启用的 `DuckDuckGo HTML + 权威技术站点加权`，并提供可选的 `自定义 SearXNG 实例地址` 输入框；
   - **打卡与外观**：每日状态刷新时间设置（默认 **`13:30`**）、主题模式选择（`暖纸日间` / `静夜暖炭` / `跟随系统`）。
2. **抓取 Prompt 模板（`prompt`）**：
   - 提供内置防浅显/防重复 Prompt 的多行编辑框、实时字数与占位说明（提示系统会在请求时自动拼接本地去重指纹列表），支持「保存修改」与「恢复默认模板」。
3. **足迹与缓冲槽（`footprint`）**：
   - **顶部三格概览卡**：`累计打卡天数`、`已沉淀卡片数`、`待推送缓冲槽余量`（显示 `N 张就绪` 水位条及「立即后台补充一批」按钮，不提前剧透未读卡片内容）；
   - **历史足迹检索列表**：支持按关键词与领域（全部 / C++ / Linux）及类型（打卡已学 / 标记已学过）筛选，点击条目可展开重温卡片正文，并提供「移出已掌握」按钮以便误触恢复。

### 4. 开发联调工作台（`#/workbench`）
当直接在常规浏览器打开页面（无 C++ WebView 宿主）时，提供一体化桌面仿真沙盘：
- 顶部提供路由快速跳转（单独检视 `#/pill`、`#/card`、`#/settings` 真实尺寸）、日夜主题一键切换、`模拟每日 13:30 刷新`、`重置演示数据` 按钮；
- 主画布同步渲染右上角悬浮窗与知识卡片，并支持随时唤出设置与足迹面板，实现前端 100% 独立闭环验收。

---

## 五、L1 ↔ L2 IPC 通信协议字典（契约基准）

C++ `webview` 注入全局异步桥函数：`window.dailycard_invoke(reqJson: string): Promise<string>`，并通过 `window.__dailycard_on_event(eventJson)` 主动广播状态变更。

### 1. 核心数据模型（DTO）
```ts
export type PillVisualState = 'unchecked' | 'checked_in' | 'unconfigured' | 'sync_error';
export type ThemeMode = 'light' | 'dark' | 'system';

export interface CardDto {
  id: string;
  groupId: string;
  domain: string;        // 如 "C++ · 异常安全与移动"
  stepIndex: number;     // 1 | 2 | 3
  stepTotal: number;     // 3
  title: string;         // 追问式标题
  body: string;          // ≤200 字精炼正文，支持行内 `code` 与 **bold**
  charCount: number;
  sourceUrl?: string;
}

export interface ShellSnapshot {
  cycleId: string;               // 如 "2026-11-25_1330"
  checkedInToday: boolean;
  pillState: PillVisualState;
  minimizedToTray: boolean;
  cardVisible: boolean;
  currentCard: CardDto | null;
  bufferedCount: number;         // 待推送槽余量 (恒定目标 ≥ 9)
  learnedTotalCount: number;     // 历史已学 + 已学过总数
  streakDays: number;            // 累计打卡周期数
  isReplenishing: boolean;       // 后台是否正在静默抓取 3x3 批次
  lastSyncError: string | null;
  theme: ThemeMode;
}

export interface AppSettingsDto {
  anthropicBaseUrl: string;
  anthropicApiKey: string;
  anthropicModel: string;
  searxngBaseUrl: string;        // 可选，留空则仅走默认 DuckDuckGo HTML + 权威站点加权
  dailyResetTime: string;        // "HH:mm"，默认 "13:30"
  theme: ThemeMode;
}

export interface HistoryItemDto {
  card: CardDto;
  reason: 'checked_in' | 'marked_known';
  consumedAt: string;            // ISO 时间戳
  cycleId: string;
}
```

### 2. RPC 方法清单（L1 请求 → L2/L3 响应）

| 方法名 (`method`) | 参数 (`params`) | 返回值 (`data`) | 交互说明 |
| :--- | :--- | :--- | :--- |
| `shell.getSnapshot` | `{}` | `ShellSnapshot` | 视图挂载时拉取当前完整状态快照 |
| `shell.toggleCard` | `{}` | `ShellSnapshot` | 点击悬浮胶囊展开或收起知识卡片窗 |
| `shell.hideCard` | `{}` | `ShellSnapshot` | 点击 `✕` / 按 `Esc` 收起卡片（不消耗当前卡片） |
| `shell.minimizeToTray` | `{}` | `ShellSnapshot` | 点击胶囊 `—` 收纳隐藏至系统托盘 |
| `shell.restoreFromTray` | `{ openCard?: boolean }` | `ShellSnapshot` | 从托盘恢复悬浮窗或直接打开卡片 |
| `shell.movePillBy` | `{ dx: number, dy: number }` | `{ ok: true }` | 拖拽胶囊移动桌面窗口位置 |
| `shell.openSettings` | `{ tab?: string }` | `{ ok: true }` | 请求宿主创建/聚焦设置与足迹窗口 |
| `card.markKnown` | `{ cardId: string }` | `ShellSnapshot` | 「已学过」：单张入去重库 + 切下一张（不触发打卡） |
| `card.nextWithCheckIn` | `{ cardId: string }` | `ShellSnapshot` | 「再来一个」：入库 + 完成今日打卡 + 立即切下一张 |
| `card.checkInAndClose` | `{ cardId: string }` | `ShellSnapshot` | 「打卡 / 阅毕收起」：入库 + 完成今日打卡 + 自动收起卡片 |
| `buffer.triggerReplenish`| `{}` | `ShellSnapshot` | 手动请求后台触发一次 `3×3` 检索抓取补货 |
| `settings.get` | `{}` | `AppSettingsDto` | 读取当前接口、检索源、重置时间与主题配置 |
| `settings.save` | `AppSettingsDto` | `AppSettingsDto` | 保存配置并立即应用主题与定时周期 |
| `settings.testConnection`| `{ baseUrl, apiKey, model }` | `{ latencyMs: number, message: string }` | 验证 Anthropic 格式接口连通性 |
| `prompt.get` | `{}` | `{ content: string, isCustom: boolean }` | 读取当前生效的抓取 Prompt 模板 |
| `prompt.save` | `{ content: string }` | `{ content: string, isCustom: boolean }` | 保存用户微调后的抓取 Prompt 模板 |
| `prompt.resetDefault` | `{}` | `{ content: string, isCustom: boolean }` | 恢复内置默认防浅显/防重复 Prompt 模板 |
| `history.list` | `{ query?: string, domain?: string }` | `HistoryItemDto[]` | 查询已学与已掌握历史卡片足迹 |
| `history.restoreCard` | `{ cardId: string }` | `ShellSnapshot` | 误触恢复：将卡片从已掌握库移回缓冲槽队首 |

### 3. 服务端主动广播事件（L2 → L1）
- `shell.stateUpdated`（负载 `ShellSnapshot`）：当后台 `3×3` 静默补货完成、每日 `13:30` 周期自动刷新、或另一窗口（如在设置页恢复卡片/切换主题）引起状态改变时，同步刷新所有活跃窗口表面。
