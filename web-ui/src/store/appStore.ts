import type {
  RpcMethodMap,
  RpcMethodName,
  SettingsTabId,
  ShellSnapshot,
  ThemeMode
} from '@/contracts/ipc';
import { getBridgeTransport, type IBridgeTransport } from '@/bridge/transport';

type SnapshotListener = (snapshot: ShellSnapshot) => void;
type TabRequestListener = (tab: SettingsTabId) => void;

export class AppStore {
  private readonly transport: IBridgeTransport;
  private snapshot: ShellSnapshot | null = null;
  private snapshotListeners = new Set<SnapshotListener>();
  private tabListeners = new Set<TabRequestListener>();
  private mediaQuery: MediaQueryList | null = null;

  constructor(transport: IBridgeTransport = getBridgeTransport()) {
    this.transport = transport;
    if (typeof window !== 'undefined' && window.matchMedia) {
      this.mediaQuery = window.matchMedia('(prefers-color-scheme: dark)');
      this.mediaQuery.addEventListener('change', () => {
        if (this.snapshot?.theme === 'system') {
          this.applyTheme('system');
        }
      });
    }

    this.transport.subscribe((evt) => {
      if (evt.event === 'shell.stateUpdated') {
        this.updateSnapshot(evt.payload);
      } else if (evt.event === 'settings.openTabRequested') {
        for (const fn of this.tabListeners) {
          fn(evt.payload.tab);
        }
      }
    });
  }

  public get runtimeMode(): 'native' | 'mock' {
    return this.transport.mode;
  }

  public get currentSnapshot(): ShellSnapshot | null {
    return this.snapshot;
  }

  public async initialize(): Promise<ShellSnapshot> {
    const snap = await this.transport.invoke('shell.getSnapshot', {});
    this.updateSnapshot(snap);
    return snap;
  }

  public async dispatch<M extends RpcMethodName>(
    method: M,
    params: RpcMethodMap[M]['params']
  ): Promise<RpcMethodMap[M]['result']> {
    const res = await this.transport.invoke(method, params);
    if (res && typeof res === 'object' && 'pillState' in res && 'bufferedCount' in res) {
      this.updateSnapshot(res as unknown as ShellSnapshot);
    }
    return res;
  }

  public subscribe(listener: SnapshotListener): () => void {
    this.snapshotListeners.add(listener);
    if (this.snapshot) {
      listener(this.snapshot);
    }
    return () => {
      this.snapshotListeners.delete(listener);
    };
  }

  public onOpenSettingsTab(listener: TabRequestListener): () => void {
    this.tabListeners.add(listener);
    return () => {
      this.tabListeners.delete(listener);
    };
  }

  public applyTheme(theme: ThemeMode): void {
    const prefersDark = this.mediaQuery?.matches ?? false;
    const effective = theme === 'system' ? (prefersDark ? 'dark' : 'light') : theme;
    document.documentElement.setAttribute('data-theme', effective);
  }

  private updateSnapshot(next: ShellSnapshot): void {
    if (
      this.snapshot?.stateVersion !== undefined &&
      next.stateVersion !== undefined &&
      next.stateVersion < this.snapshot.stateVersion
    ) {
      return;
    }
    this.snapshot = next;
    this.applyTheme(next.theme);
    for (const listener of this.snapshotListeners) {
      listener(next);
    }
  }
}

export const appStore = new AppStore();
