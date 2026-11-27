import seedGroupsJson from '@resources/seed_cards.json';
import defaultPromptMarkdown from '@resources/prompts/default_curator.md?raw';
import type {
  AppSettingsDto,
  CardDto,
  HistoryItemDto,
  PillVisualState,
  PromptDto,
  RpcMethodMap,
  RpcMethodName,
  ServerEvent,
  SettingsTabId,
  ShellSnapshot
} from '@/contracts/ipc';
import type { IBridgeTransport, ServerEventListener } from './transport';

interface SeedGroupRaw {
  groupId: string;
  domain: string;
  cards: Array<{
    id: string;
    stepIndex: number;
    stepTotal: number;
    title: string;
    body: string;
    sourceUrl?: string;
  }>;
}

interface PersistedMockState {
  cycleId: string;
  checkedInToday: boolean;
  minimizedToTray: boolean;
  cardVisible: boolean;
  streakDays: number;
  replenishBatchIdx: number;
  buffer: CardDto[];
  history: HistoryItemDto[];
  settings: AppSettingsDto;
  customPrompt: string | null;
}

const STORAGE_KEY = 'dailycard_webui_mock_v1';

const STANDBY_CURATED_GROUPS: SeedGroupRaw[] = [
  {
    groupId: 'dyn-linux-vm-cow',
    domain: 'Linux · 虚拟内存与页表',
    cards: [
      {
        id: 'dyn-g4-1',
        stepIndex: 1,
        stepTotal: 3,
        title: 'fork() 写时复制（COW）为什么在父进程只读时仍可能引发微抖动？',
        body: '`fork()` 虽不拷贝物理页，但必须拷贝父进程页表项（PTE），将所有私有可写页在父子页表中统一改标为**只读**并刷新 TLB。若父进程内存达数十 GB（如 Redis 快照），仅拷贝多级页表即可耗时数十毫秒；随后父进程首次写原内存还会密集触发缺页中断分配新页。',
        sourceUrl: 'https://man7.org/linux/man-pages/man2/fork.2.html'
      },
      {
        id: 'dyn-g4-2',
        stepIndex: 2,
        stepTotal: 3,
        title: '开启透明大页（THP）后，为什么 fork() + COW 会导致内存暴涨？',
        body: '常规物理页为 `4KB`，而透明大页（THP）单页达 `2MB`。当子进程备份期间父进程仅修改某页内 1 个字节的指针或计数器，COW 缺页路径按大页粒度复制时，单次微小写入就会触发整块 `2MB` 物理页重分配与拷贝，放大 512 倍写开销并推高延迟毛刺。',
        sourceUrl: 'https://docs.kernel.org/admin-guide/mm/transhuge.html'
      },
      {
        id: 'dyn-g4-3',
        stepIndex: 3,
        stepTotal: 3,
        title: '既然 fork 有页表复制开销，现代服务拉起外部命令为何优先用 posix_spawn？',
        body: '若子进程紧接着调用 `execve` 替换镜像，费力拷贝的父进程页表瞬间全部作废。现代 `posix_spawn` 底层采用 `clone(CLONE_VM | CLONE_VFORK)`，让子进程短暂借用父进程地址空间直至 `exec` 完成，彻底跳过页表克隆与 TLB 刷空，在大内存进程中可将耗时压至亚毫秒级。',
        sourceUrl: 'https://man7.org/linux/man-pages/man3/posix_spawn.3.html'
      }
    ]
  },
  {
    groupId: 'dyn-cpp-memory-order',
    domain: 'C++ · 并发与内存序',
    cards: [
      {
        id: 'dyn-g5-1',
        stepIndex: 1,
        stepTotal: 3,
        title: 'volatile 在 C++ 多线程中为什么完全不能替代 std::atomic？',
        body: 'C++ 标准中 `volatile` 仅为 MMIO 硬件寄存器设计，只禁止编译器优化掉对该变量的读写，**既不保证操作原子性，也不插入任何 CPU 内存屏障**。在弱内存序架构（如 ARM64）或乱序执行下，普通读写仍会跨过 `volatile` 重排，多线程并发读写直接构成数据竞争 UB。',
        sourceUrl: 'https://en.cppreference.com/w/cpp/language/cv'
      },
      {
        id: 'dyn-g5-2',
        stepIndex: 2,
        stepTotal: 3,
        title: 'acquire-release 内存序相比默认的 seq_cst 究竟省掉了什么开销？',
        body: '`memory_order_seq_cst` 要求所有线程观测到全局唯一的全序修改顺序，在 x86 上写操作需使用带锁前缀的 `XCHG` 或 `MFENCE` 排空 Store Buffer；而 `release/acquire` 仅建立配对原子变量间的单向同步，在 x86 TSO 模型下直接编译为普通 `MOV` 指令，零硬件屏障开销。',
        sourceUrl: 'https://en.cppreference.com/w/cpp/atomic/memory_order'
      },
      {
        id: 'dyn-g5-3',
        stepIndex: 3,
        stepTotal: 3,
        title: '既然原子变量已无锁，为什么两个高频自增的 atomic 紧挨着放性能反而雪崩？',
        body: '这是典型的**伪共享（False Sharing）**：CPU 缓存一致性协议（MESI）以缓存行（通常 `64` 字节）为最小失效单位。两个无关的 8 字节 `std::atomic` 落在同一缓存行时，核心 A 写入变量 1 会迫使核心 B 整行缓存失效重取。需用 `alignas(64)` 将高频写成员隔离到独立缓存行。',
        sourceUrl: 'https://en.cppreference.com/w/cpp/thread/hardware_destructive_interference_size'
      }
    ]
  },
  {
    groupId: 'dyn-linux-tcp-queue',
    domain: 'Linux · TCP 网络栈细节',
    cards: [
      {
        id: 'dyn-g6-1',
        stepIndex: 1,
        stepTotal: 3,
        title: '服务端出现大量 CLOSE_WAIT 与大量 TIME_WAIT 本质区别是什么？',
        body: '主动关闭方发完最后一次 ACK 进入 `TIME_WAIT`（持续 2MSL），属协议正常保护机制；而被动关闭方收到对端 FIN 回复 ACK 后进入 `CLOSE_WAIT`，等待本进程调用 `close()` 发出己方 FIN。若堆积大量 `CLOSE_WAIT`，几乎必是业务代码泄漏了 fd（读到 0 未及时关闭）。',
        sourceUrl: 'https://man7.org/linux/man-pages/man7/tcp.7.html'
      },
      {
        id: 'dyn-g6-2',
        stepIndex: 2,
        stepTotal: 3,
        title: '为什么高并发网关严禁开启历史参数 tcp_tw_recycle（Linux 4.12 已移除）？',
        body: '`tcp_tw_recycle` 依赖 TCP 时间戳单调递增来快速回收同源 IP 的 `TIME_WAIT` 槽位。但在公网 NAT 网关或四层负载均衡后，多台不同主机共享同一出口公网 IP，各自内核启动时间不同导致时间戳乱序，晚到的低时间戳 SYN 包会被服务端直接静默丢弃，引发大面积连接超时。',
        sourceUrl: 'https://lwn.net/Articles/726917/'
      },
      {
        id: 'dyn-g6-3',
        stepIndex: 3,
        stepTotal: 3,
        title: '全连接队列（Accept Queue）满溢时，客户端为何有时表现为卡顿有时直接收到 RST？',
        body: '由内核参数 `tcp_abort_on_overflow` 决定：默认为 `0`，服务端静默丢弃第三次握手的 ACK，装作未收到，借助客户端重传机制争取应用层 `accept` 消化时间（表现为偶发延迟毛刺）；若设为 `1`，服务端直接回发 `RST` 强制报错 `Connection reset by peer`。',
        sourceUrl: 'https://man7.org/linux/man-pages/man7/tcp.7.html'
      }
    ]
  }
];

function stripInlineMarkupCount(body: string): number {
  return body.replace(/`/g, '').replace(/\*\*/g, '').length;
}

function flattenGroups(groups: SeedGroupRaw[], suffix = ''): CardDto[] {
  const result: CardDto[] = [];
  for (const g of groups) {
    for (const c of g.cards) {
      const title = suffix ? `${c.title}${suffix}` : c.title;
      result.push({
        id: suffix ? `${c.id}-${Date.now()}-${Math.random().toString(36).slice(2, 6)}` : c.id,
        groupId: g.groupId,
        domain: g.domain,
        stepIndex: c.stepIndex,
        stepTotal: c.stepTotal,
        title,
        body: c.body,
        charCount: stripInlineMarkupCount(c.body),
        sourceUrl: c.sourceUrl
      });
    }
  }
  return result;
}

function computeLogicalCycleId(resetTime: string, now = new Date()): string {
  const [hhStr = '13', mmStr = '30'] = resetTime.split(':');
  const resetMinutes = Number(hhStr) * 60 + Number(mmStr);
  const curMinutes = now.getHours() * 60 + now.getMinutes();
  const anchor = new Date(now);
  if (curMinutes < resetMinutes) {
    anchor.setDate(anchor.getDate() - 1);
  }
  const yyyy = anchor.getFullYear();
  const mm = String(anchor.getMonth() + 1).padStart(2, '0');
  const dd = String(anchor.getDate()).padStart(2, '0');
  return `${yyyy}-${mm}-${dd}_${hhStr}${mmStr}`;
}

export class MockBridgeTransport implements IBridgeTransport {
  public readonly mode = 'mock' as const;
  private listeners = new Set<ServerEventListener>();
  private state: PersistedMockState;
  private stateVersion = 0;
  private isReplenishing = false;
  private lastSyncError: string | null = null;
  private channel: BroadcastChannel | null = null;

  constructor() {
    this.state = this.loadOrCreateInitialState();
    if (typeof BroadcastChannel !== 'undefined') {
      this.channel = new BroadcastChannel('dailycard_mock_bus');
      this.channel.onmessage = (ev) => {
        if (ev.data?.type === 'SYNC_STATE') {
          this.state = this.loadOrCreateInitialState();
          this.emit({ event: 'shell.stateUpdated', payload: this.buildSnapshot() });
        } else if (ev.data?.type === 'OPEN_SETTINGS_TAB') {
          this.emit({
            event: 'settings.openTabRequested',
            payload: { tab: ev.data.tab as SettingsTabId }
          });
        }
      };
    }
  }

  private createFreshState(): PersistedMockState {
    const defaultReset = '13:30';
    return {
      cycleId: computeLogicalCycleId(defaultReset),
      checkedInToday: false,
      minimizedToTray: false,
      cardVisible: true,
      streakDays: 3,
      replenishBatchIdx: 0,
      buffer: flattenGroups(seedGroupsJson as SeedGroupRaw[]),
      history: [],
      settings: {
        anthropicBaseUrl: 'https://api.anthropic.com',
        anthropicApiKey: '',
        anthropicModel: 'claude-sonnet-4-6',
        searxngBaseUrl: '',
        dailyResetTime: defaultReset,
        theme: 'light'
      },
      customPrompt: null
    };
  }

  private loadOrCreateInitialState(): PersistedMockState {
    try {
      const raw = localStorage.getItem(STORAGE_KEY);
      if (raw) {
        const parsed = JSON.parse(raw) as PersistedMockState;
        if (Array.isArray(parsed.buffer) && parsed.settings) {
          return parsed;
        }
      }
    } catch {
      // ignore corrupted storage
    }
    const fresh = this.createFreshState();
    this.persist(fresh, false);
    return fresh;
  }

  private persist(next: PersistedMockState = this.state, broadcast = true): void {
    this.state = next;
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(this.state));
    } catch {
      // ignore quota error
    }
    if (broadcast) {
      this.channel?.postMessage({ type: 'SYNC_STATE' });
      this.emit({ event: 'shell.stateUpdated', payload: this.buildSnapshot() });
    }
  }

  private emit(evt: ServerEvent): void {
    for (const listener of this.listeners) {
      listener(evt);
    }
  }

  private buildSnapshot(): ShellSnapshot {
    let pillState: PillVisualState = 'unchecked';
    if (this.state.checkedInToday) {
      pillState = 'checked_in';
    } else if (this.state.buffer.length === 0 && !this.state.settings.anthropicApiKey) {
      pillState = 'unconfigured';
    } else if (this.state.buffer.length === 0 && this.lastSyncError) {
      pillState = 'sync_error';
    }

    return {
      stateVersion: ++this.stateVersion,
      cycleId: this.state.cycleId,
      checkedInToday: this.state.checkedInToday,
      pillState,
      minimizedToTray: this.state.minimizedToTray,
      cardVisible: this.state.cardVisible,
      currentCard: this.state.buffer[0] ?? null,
      bufferedCount: this.state.buffer.length,
      learnedTotalCount: this.state.history.length,
      streakDays: this.state.streakDays,
      isReplenishing: this.isReplenishing,
      lastSyncError: this.lastSyncError,
      theme: this.state.settings.theme,
      dailyResetTime: this.state.settings.dailyResetTime
    };
  }

  private maybeReplenishInBackground(force = false): void {
    if (this.isReplenishing) return;
    if (!force && this.state.buffer.length >= 9) return;

    // In mock mode, replenish whenever forced or when buffer drops < 9
    this.isReplenishing = true;
    this.emit({ event: 'shell.stateUpdated', payload: this.buildSnapshot() });

    setTimeout(() => {
      const batchNo = this.state.replenishBatchIdx;
      const suffix = batchNo > 0 ? ` · 批次#${batchNo + 1}` : '';
      const appended = flattenGroups(STANDBY_CURATED_GROUPS, suffix);
      this.state.replenishBatchIdx += 1;
      this.state.buffer.push(...appended);
      this.isReplenishing = false;
      this.lastSyncError = null;
      this.persist(this.state, true);
    }, 850);
  }

  private consumeFrontCard(cardId: string, reason: 'checked_in' | 'marked_known'): void {
    const idx = this.state.buffer.findIndex((c) => c.id === cardId);
    const targetIdx = idx >= 0 ? idx : 0;
    const [consumed] = this.state.buffer.splice(targetIdx, 1);
    if (consumed) {
      this.state.history.unshift({
        card: consumed,
        reason,
        consumedAt: new Date().toISOString(),
        cycleId: this.state.cycleId
      });
    }
    if (this.state.buffer.length < 9) {
      this.maybeReplenishInBackground(false);
    }
  }

  public async invoke<M extends RpcMethodName>(
    method: M,
    params: RpcMethodMap[M]['params']
  ): Promise<RpcMethodMap[M]['result']> {
    switch (method) {
      case 'shell.getSnapshot':
        return this.buildSnapshot() as RpcMethodMap[M]['result'];

      case 'shell.toggleCard':
        this.state.minimizedToTray = false;
        this.state.cardVisible = !this.state.cardVisible;
        this.persist();
        return this.buildSnapshot() as RpcMethodMap[M]['result'];

      case 'shell.hideCard':
        this.state.cardVisible = false;
        this.persist();
        return this.buildSnapshot() as RpcMethodMap[M]['result'];

      case 'shell.minimizeToTray':
        this.state.minimizedToTray = true;
        this.state.cardVisible = false;
        this.persist();
        return this.buildSnapshot() as RpcMethodMap[M]['result'];

      case 'shell.restoreFromTray': {
        const p = params as RpcMethodMap['shell.restoreFromTray']['params'];
        this.state.minimizedToTray = false;
        if (typeof p.openCard === 'boolean') {
          this.state.cardVisible = p.openCard;
        }
        this.persist();
        return this.buildSnapshot() as RpcMethodMap[M]['result'];
      }

      case 'shell.movePillBy':
        return { ok: true } as RpcMethodMap[M]['result'];

      case 'shell.openSettings': {
        const p = params as RpcMethodMap['shell.openSettings']['params'];
        const tab: SettingsTabId = p.tab || 'config';
        this.emit({ event: 'settings.openTabRequested', payload: { tab } });
        this.channel?.postMessage({ type: 'OPEN_SETTINGS_TAB', tab });
        return { ok: true } as RpcMethodMap[M]['result'];
      }

      case 'card.markKnown': {
        const p = params as RpcMethodMap['card.markKnown']['params'];
        this.consumeFrontCard(p.cardId, 'marked_known');
        this.persist();
        return this.buildSnapshot() as RpcMethodMap[M]['result'];
      }

      case 'card.nextWithCheckIn': {
        const p = params as RpcMethodMap['card.nextWithCheckIn']['params'];
        if (!this.state.checkedInToday) {
          this.state.checkedInToday = true;
          this.state.streakDays += 1;
        }
        this.consumeFrontCard(p.cardId, 'checked_in');
        this.state.cardVisible = true;
        this.persist();
        return this.buildSnapshot() as RpcMethodMap[M]['result'];
      }

      case 'card.checkInAndClose': {
        const p = params as RpcMethodMap['card.checkInAndClose']['params'];
        if (!this.state.checkedInToday) {
          this.state.checkedInToday = true;
          this.state.streakDays += 1;
        }
        this.consumeFrontCard(p.cardId, 'checked_in');
        this.state.cardVisible = false;
        this.persist();
        return this.buildSnapshot() as RpcMethodMap[M]['result'];
      }

      case 'buffer.triggerReplenish':
        this.maybeReplenishInBackground(true);
        return this.buildSnapshot() as RpcMethodMap[M]['result'];

      case 'settings.get':
        return { ...this.state.settings } as RpcMethodMap[M]['result'];

      case 'settings.save': {
        const nextSettings = params as AppSettingsDto;
        this.state.settings = { ...nextSettings };
        this.persist();
        return { ...this.state.settings } as RpcMethodMap[M]['result'];
      }

      case 'settings.testConnection': {
        const p = params as RpcMethodMap['settings.testConnection']['params'];
        await new Promise((r) => setTimeout(r, 380));
        if (!p.baseUrl.startsWith('http')) {
          return {
            ok: false,
            latencyMs: 0,
            message: 'Base URL 需以 http:// 或 https:// 开头'
          } as RpcMethodMap[M]['result'];
        }
        if (!p.apiKey.trim()) {
          return {
            ok: false,
            latencyMs: 0,
            message: '请填写 Anthropic API Key 后再测试'
          } as RpcMethodMap[M]['result'];
        }
        return {
          ok: true,
          latencyMs: 142,
          message: `接口协议校验就绪（目标模型：${p.model || 'claude-sonnet-4-6'}）`
        } as RpcMethodMap[M]['result'];
      }

      case 'prompt.get': {
        const dto: PromptDto = {
          content: this.state.customPrompt ?? defaultPromptMarkdown.trim(),
          isCustom: this.state.customPrompt !== null
        };
        return dto as RpcMethodMap[M]['result'];
      }

      case 'prompt.save': {
        const p = params as RpcMethodMap['prompt.save']['params'];
        const trimmed = p.content.trim();
        this.state.customPrompt =
          trimmed === defaultPromptMarkdown.trim() ? null : trimmed;
        this.persist();
        return {
          content: this.state.customPrompt ?? defaultPromptMarkdown.trim(),
          isCustom: this.state.customPrompt !== null
        } as RpcMethodMap[M]['result'];
      }

      case 'prompt.resetDefault':
        this.state.customPrompt = null;
        this.persist();
        return {
          content: defaultPromptMarkdown.trim(),
          isCustom: false
        } as RpcMethodMap[M]['result'];

      case 'history.list': {
        const p = params as RpcMethodMap['history.list']['params'];
        const q = (p.query || '').trim().toLowerCase();
        const domainFilter = (p.domain || 'all').toLowerCase();
        const reasonFilter = p.reason || 'all';

        const filtered = this.state.history.filter((item) => {
          if (domainFilter !== 'all') {
            if (!item.card.domain.toLowerCase().includes(domainFilter)) {
              return false;
            }
          }
          if (reasonFilter !== 'all' && item.reason !== reasonFilter) {
            return false;
          }
          if (q) {
            const hay = `${item.card.title} ${item.card.body} ${item.card.domain}`.toLowerCase();
            if (!hay.includes(q)) return false;
          }
          return true;
        });
        return filtered as RpcMethodMap[M]['result'];
      }

      case 'history.restoreCard': {
        const p = params as RpcMethodMap['history.restoreCard']['params'];
        const idx = this.state.history.findIndex((h) => h.card.id === p.cardId);
        if (idx >= 0) {
          const [restored] = this.state.history.splice(idx, 1);
          this.state.buffer.unshift(restored.card);
          this.persist();
        }
        return this.buildSnapshot() as RpcMethodMap[M]['result'];
      }

      case 'debug.simulateNextCycle':
        this.state.checkedInToday = false;
        this.state.minimizedToTray = false;
        this.state.cardVisible = false;
        this.state.cycleId = `${new Date().toISOString().slice(0, 10)}_${this.state.settings.dailyResetTime.replace(':', '')}_next`;
        this.persist();
        return this.buildSnapshot() as RpcMethodMap[M]['result'];

      case 'debug.resetDemoState':
        this.isReplenishing = false;
        this.lastSyncError = null;
        this.persist(this.createFreshState(), true);
        return this.buildSnapshot() as RpcMethodMap[M]['result'];

      default:
        throw new Error(`Unsupported mock RPC method: ${String(method)}`);
    }
  }

  public subscribe(listener: ServerEventListener): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }
}
