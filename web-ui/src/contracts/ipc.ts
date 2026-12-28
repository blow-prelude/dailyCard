export type PillVisualState = 'unchecked' | 'checked_in' | 'unconfigured' | 'sync_error';
export type ThemeMode = 'light' | 'dark' | 'system';
export type ConsumeReason = 'checked_in' | 'marked_known';
export type SettingsTabId = 'config' | 'prompt' | 'footprint';

export interface CardDto {
  id: string;
  groupId: string;
  domain: string;
  stepIndex: number;
  stepTotal: number;
  title: string;
  body: string;
  charCount: number;
  sourceUrl?: string;
}

export interface ShellSnapshot {
  stateVersion?: number;
  cycleId: string;
  checkedInToday: boolean;
  pillState: PillVisualState;
  minimizedToTray: boolean;
  cardVisible: boolean;
  currentCard: CardDto | null;
  bufferedCount: number;
  learnedTotalCount: number;
  streakDays: number;
  isReplenishing: boolean;
  replenishStage?: string | null;
  lastSyncError: string | null;
  theme: ThemeMode;
  dailyResetTime: string;
}

export interface AppSettingsDto {
  anthropicBaseUrl: string;
  anthropicApiKey: string;
  anthropicModel: string;
  searxngBaseUrl: string;
  dailyResetTime: string;
  theme: ThemeMode;
}

export interface PromptTemplateDto {
  id: string;
  name: string;
  content: string;
  isBuiltin: boolean;
}

export interface PromptCatalogDto {
  activeId: string;
  templates: PromptTemplateDto[];
}

export interface HistoryItemDto {
  card: CardDto;
  reason: ConsumeReason;
  consumedAt: string;
  cycleId: string;
}

export interface ConnectionTestResult {
  ok: boolean;
  latencyMs: number;
  message: string;
}

export interface RpcMethodMap {
  'shell.getSnapshot': {
    params: Record<string, never>;
    result: ShellSnapshot;
  };
  'shell.toggleCard': {
    params: Record<string, never>;
    result: ShellSnapshot;
  };
  'shell.hideCard': {
    params: Record<string, never>;
    result: ShellSnapshot;
  };
  'shell.minimizeToTray': {
    params: Record<string, never>;
    result: ShellSnapshot;
  };
  'shell.restoreFromTray': {
    params: { openCard?: boolean };
    result: ShellSnapshot;
  };
  'shell.beginPillDrag': {
    params: { x: number; y: number };
    result: { captured: boolean };
  };
  'shell.movePillBy': {
    params: { dx: number; dy: number };
    result: { ok: boolean };
  };
  'shell.openSettings': {
    params: { tab?: SettingsTabId };
    result: { ok: boolean };
  };
  'card.markKnown': {
    params: { cardId: string };
    result: ShellSnapshot;
  };
  'card.nextWithCheckIn': {
    params: { cardId: string };
    result: ShellSnapshot;
  };
  'card.checkInAndClose': {
    params: { cardId: string };
    result: ShellSnapshot;
  };
  'buffer.triggerReplenish': {
    params: Record<string, never>;
    result: ShellSnapshot;
  };
  'settings.get': {
    params: Record<string, never>;
    result: AppSettingsDto;
  };
  'settings.save': {
    params: AppSettingsDto;
    result: AppSettingsDto;
  };
  'settings.testConnection': {
    params: { baseUrl: string; apiKey: string; model: string };
    result: ConnectionTestResult;
  };
  'prompt.getCatalog': {
    params: Record<string, never>;
    result: PromptCatalogDto;
  };
  'prompt.select': {
    params: { id: string };
    result: PromptCatalogDto;
  };
  'prompt.create': {
    params: { name: string; content: string; setActive?: boolean };
    result: PromptCatalogDto;
  };
  'prompt.update': {
    params: { id: string; name: string; content: string };
    result: PromptCatalogDto;
  };
  'prompt.delete': {
    params: { id: string };
    result: PromptCatalogDto;
  };
  'history.list': {
    params: { query?: string; domain?: string; reason?: string };
    result: HistoryItemDto[];
  };
  'history.restoreCard': {
    params: { cardId: string };
    result: ShellSnapshot;
  };
  'debug.simulateNextCycle': {
    params: Record<string, never>;
    result: ShellSnapshot;
  };
  'debug.resetDemoState': {
    params: Record<string, never>;
    result: ShellSnapshot;
  };
}

export type RpcMethodName = keyof RpcMethodMap;

export interface RpcRequestEnvelope<M extends RpcMethodName = RpcMethodName> {
  id: string;
  method: M;
  params: RpcMethodMap[M]['params'];
}

export interface RpcResponseEnvelope<T = unknown> {
  id: string;
  ok: boolean;
  data?: T;
  error?: {
    code: string;
    message: string;
  } | null;
}

export type ServerEvent =
  | {
      event: 'shell.stateUpdated';
      payload: ShellSnapshot;
    }
  | {
      event: 'settings.openTabRequested';
      payload: { tab: SettingsTabId };
    };
