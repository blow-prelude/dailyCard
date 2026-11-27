import type {
  AppSettingsDto,
  HistoryItemDto,
  PromptCatalogDto,
  PromptTemplateDto,
  SettingsTabId,
  ShellSnapshot,
  ThemeMode
} from '@/contracts/ipc';
import { appStore } from '@/store/appStore';
import { createSvgIcon, ICONS } from '@/utils/dom';
import { formatConsumedTime, renderSafeCardBody } from '@/utils/safeText';

const PROMPT_SKELETON_TEMPLATE = `你是一位资深技术研发导师，面向日常一线开发的工程师。请结合检索到的权威技术资料，生成 3 组互不重叠的工程实战知识点，每组包含 3 个由浅入深、紧密递进的知识点（共 9 个）。

【选题与深度准则】
1. 聚焦领域：（在此填写你关注的技术栈、模块方向与期望难度梯度）
2. 讲透因果：拒绝干瘪概念罗列，结合实际工程场景讲清底层运行机制、常见踩坑原因与最佳实践。
3. 组内三阶递进：第 1 张讲清核心工作机制，第 2 张剖析边界条件或典型缺陷原因，第 3 张给出工程解法或排查手段。
4. 严格去重：绝不可与系统自动附加的【已学与在途主题清单】重复。

【单卡输出规范】
- 标题：具体的追问式问题（建议 45 个字符以内，硬上限 60 字符）。
- 正文：直奔机制因果与实用结论，关键符号以反引号包裹，核心强调以双星号包裹，全文控制在 120～185 个字符以内（绝对不超过 200 字）。`;

export interface SettingsMountOptions {
  initialTab?: SettingsTabId;
  showCloseButton?: boolean;
  onClose?: () => void;
}

export function mountSettingsWidget(
  container: HTMLElement,
  options: SettingsMountOptions = {}
): () => void {
  container.replaceChildren();

  let activeTab: SettingsTabId = options.initialTab || 'config';
  let currentSettings: AppSettingsDto = {
    anthropicBaseUrl: 'https://api.anthropic.com',
    anthropicApiKey: '',
    anthropicModel: 'claude-sonnet-4-6',
    searxngBaseUrl: '',
    dailyResetTime: '13:30',
    theme: 'light'
  };
  let promptCatalog: PromptCatalogDto = {
    activeId: 'builtin-practical',
    templates: []
  };
  let selectedPromptId = 'builtin-practical';
  let isCreatingPrompt = false;
  let draftPromptName = '';
  let draftPromptContent = '';
  let pendingDeletePromptId: string | null = null;
  let deleteConfirmTimer: number | undefined;
  let historyItems: HistoryItemDto[] = [];
  let historyQuery = '';
  let historyDomain = 'all';
  let historyReason = 'all';
  const expandedHistoryIds = new Set<string>();

  const shell = document.createElement('div');
  shell.className =
    'w-full h-full bg-paper text-ink flex overflow-hidden rounded-card border border-line';

  // Left Navigation Sidebar
  const sidebar = document.createElement('aside');
  sidebar.className =
    'w-44 shrink-0 bg-paper-subtle border-r border-line p-4 flex flex-col justify-between select-none';

  const brandBox = document.createElement('div');
  const brandTitle = document.createElement('div');
  brandTitle.className = 'text-sm font-semibold tracking-wide text-ink flex items-center gap-2';
  brandTitle.append(createSvgIcon(ICONS.trayCard, 'w-4 h-4 text-accent'));
  const brandName = document.createElement('span');
  brandName.textContent = 'DailyCard';
  brandTitle.appendChild(brandName);

  const brandSub = document.createElement('p');
  brandSub.className = 'text-xs text-ink-muted mt-1';
  brandSub.textContent = '每日技术拾遗 · 设置';
  brandBox.append(brandTitle, brandSub);

  const navList = document.createElement('nav');
  navList.className = 'mt-5 space-y-1 flex-1';

  const navItems: Array<{ id: SettingsTabId; label: string; icon: string }> = [
    { id: 'config', label: '接口与偏好', icon: ICONS.sliders },
    { id: 'prompt', label: '抓取 Prompt', icon: ICONS.fileText },
    { id: 'footprint', label: '足迹与缓冲槽', icon: ICONS.bookmark }
  ];

  const navButtons = new Map<SettingsTabId, HTMLButtonElement>();
  for (const item of navItems) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className =
      'dc-ease w-full px-3 py-2 rounded-xl text-xs font-medium flex items-center gap-2 text-left';
    btn.append(createSvgIcon(item.icon, 'w-3.5 h-3.5 shrink-0'));
    const textSpan = document.createElement('span');
    textSpan.textContent = item.label;
    btn.appendChild(textSpan);
    btn.addEventListener('click', () => {
      switchTab(item.id);
    });
    navButtons.set(item.id, btn);
    navList.appendChild(btn);
  }

  const sidebarFooter = document.createElement('div');
  sidebarFooter.className = 'pt-3 border-t border-line text-xs text-ink-muted space-y-0.5';
  const cycleHintEl = document.createElement('div');
  cycleHintEl.textContent = '每日 13:30 刷新周期';
  const modeHintEl = document.createElement('div');
  modeHintEl.className = 'text-ink-faint';
  modeHintEl.textContent =
    appStore.runtimeMode === 'native' ? 'C++ WebView 宿主模式' : '浏览器独立仿真模式';
  sidebarFooter.append(cycleHintEl, modeHintEl);

  sidebar.append(brandBox, navList, sidebarFooter);

  // Right Main Content Area
  const mainCol = document.createElement('div');
  mainCol.className = 'flex-1 flex flex-col min-w-0 bg-paper';

  const topHeader = document.createElement('header');
  topHeader.className =
    'h-12 px-6 border-b border-line flex items-center justify-between shrink-0';
  const headerTitle = document.createElement('h1');
  headerTitle.className = 'text-sm font-semibold text-ink';
  const headerRight = document.createElement('div');
  headerRight.className = 'flex items-center gap-2';

  const feedbackBanner = document.createElement('span');
  feedbackBanner.className = 'text-xs text-sagedot opacity-0 dc-ease';
  headerRight.appendChild(feedbackBanner);

  if (options.showCloseButton && options.onClose) {
    const closeBtn = document.createElement('button');
    closeBtn.type = 'button';
    closeBtn.className =
      'dc-ease w-7 h-7 rounded-lg flex items-center justify-center text-ink-muted hover:bg-paper-subtle hover:text-ink';
    closeBtn.appendChild(createSvgIcon(ICONS.close, 'w-4 h-4'));
    closeBtn.addEventListener('click', () => options.onClose?.());
    headerRight.appendChild(closeBtn);
  }

  topHeader.append(headerTitle, headerRight);

  const bodyPane = document.createElement('div');
  bodyPane.className = 'flex-1 overflow-y-auto p-6';

  mainCol.append(topHeader, bodyPane);
  shell.append(sidebar, mainCol);
  container.appendChild(shell);

  let feedbackTimer: number | undefined;
  const flashFeedback = (msg: string, isError = false) => {
    feedbackBanner.textContent = msg;
    feedbackBanner.className = `text-xs dc-ease opacity-100 ${
      isError ? 'text-danger' : 'text-sagedot'
    }`;
    window.clearTimeout(feedbackTimer);
    feedbackTimer = window.setTimeout(() => {
      feedbackBanner.classList.remove('opacity-100');
      feedbackBanner.classList.add('opacity-0');
    }, 2400);
  };

  // --- Tab 1: Config Pane ---
  const configPane = document.createElement('div');
  configPane.className = 'space-y-5 max-w-xl';

  const buildField = (label: string, hint?: string) => {
    const wrap = document.createElement('div');
    wrap.className = 'space-y-1';
    const lbl = document.createElement('label');
    lbl.className = 'block text-xs font-medium text-ink';
    lbl.textContent = label;
    wrap.appendChild(lbl);
    if (hint) {
      const h = document.createElement('p');
      h.className = 'text-xs text-ink-muted';
      h.textContent = hint;
      wrap.appendChild(h);
    }
    return wrap;
  };

  const inputBaseUrl = document.createElement('input');
  inputBaseUrl.type = 'url';
  inputBaseUrl.placeholder = 'https://api.anthropic.com';
  inputBaseUrl.className =
    'w-full px-3 py-1.5 rounded-lg border border-line-strong bg-paper-elevated text-xs font-mono text-ink focus:outline-none focus:border-accent';

  const inputApiKey = document.createElement('input');
  inputApiKey.type = 'password';
  inputApiKey.placeholder = 'sk-ant-api03-...';
  inputApiKey.className =
    'flex-1 px-3 py-1.5 rounded-lg border border-line-strong bg-paper-elevated text-xs font-mono text-ink focus:outline-none focus:border-accent';

  const btnToggleKey = document.createElement('button');
  btnToggleKey.type = 'button';
  btnToggleKey.className =
    'dc-ease px-2.5 py-1.5 rounded-lg border border-line bg-paper-subtle hover:border-line-strong text-ink-muted hover:text-ink';
  btnToggleKey.title = '显示 / 隐藏 API Key';
  btnToggleKey.appendChild(createSvgIcon(ICONS.eye, 'w-3.5 h-3.5'));
  btnToggleKey.addEventListener('click', () => {
    inputApiKey.type = inputApiKey.type === 'password' ? 'text' : 'password';
  });

  const btnTestConn = document.createElement('button');
  btnTestConn.type = 'button';
  btnTestConn.className =
    'dc-ease px-3 py-1.5 rounded-lg border border-line-strong bg-paper-elevated hover:border-accent text-xs text-ink shrink-0';
  btnTestConn.textContent = '测试连通性';

  const connTestStatus = document.createElement('p');
  connTestStatus.className = 'text-xs text-ink-muted hidden';

  btnTestConn.addEventListener('click', async () => {
    btnTestConn.disabled = true;
    btnTestConn.textContent = '校验中…';
    connTestStatus.classList.remove('hidden');
    connTestStatus.className = 'text-xs text-ink-muted';
    connTestStatus.textContent = '正在验证 Anthropic Messages 接口…';
    try {
      const res = await appStore.dispatch('settings.testConnection', {
        baseUrl: inputBaseUrl.value.trim(),
        apiKey: inputApiKey.value.trim(),
        model: inputModel.value.trim()
      });
      connTestStatus.className = `text-xs ${res.ok ? 'text-sagedot' : 'text-danger'}`;
      connTestStatus.textContent = res.ok
        ? `✓ ${res.message}（${res.latencyMs}ms）`
        : `✕ ${res.message}`;
    } finally {
      btnTestConn.disabled = false;
      btnTestConn.textContent = '测试连通性';
    }
  });

  const inputModel = document.createElement('input');
  inputModel.type = 'text';
  inputModel.placeholder = 'claude-sonnet-4-6';
  inputModel.className =
    'w-full px-3 py-1.5 rounded-lg border border-line-strong bg-paper-elevated text-xs font-mono text-ink focus:outline-none focus:border-accent';

  const inputSearxng = document.createElement('input');
  inputSearxng.type = 'url';
  inputSearxng.placeholder = '留空则默认使用 DuckDuckGo HTML + 权威技术站点加权检索';
  inputSearxng.className =
    'w-full px-3 py-1.5 rounded-lg border border-line-strong bg-paper-elevated text-xs font-mono text-ink focus:outline-none focus:border-accent';

  const inputResetTime = document.createElement('input');
  inputResetTime.type = 'time';
  inputResetTime.value = '13:30';
  inputResetTime.className =
    'px-3 py-1.5 rounded-lg border border-line-strong bg-paper-elevated text-xs font-mono text-ink focus:outline-none focus:border-accent';

  const themeGroup = document.createElement('div');
  themeGroup.className = 'inline-flex rounded-lg border border-line bg-paper-subtle p-0.5';
  const themeChoices: Array<{ value: ThemeMode; label: string }> = [
    { value: 'light', label: '暖纸日间' },
    { value: 'dark', label: '静夜暖炭' },
    { value: 'system', label: '跟随系统' }
  ];
  const themeBtns = new Map<ThemeMode, HTMLButtonElement>();
  let selectedTheme: ThemeMode = 'light';

  const updateThemeBtnStyles = () => {
    for (const [mode, btn] of themeBtns.entries()) {
      const active = mode === selectedTheme;
      btn.className = active
        ? 'dc-ease px-3 py-1 rounded-md bg-paper-elevated text-ink text-xs font-medium shadow-sm'
        : 'dc-ease px-3 py-1 rounded-md text-ink-muted hover:text-ink text-xs';
    }
  };

  for (const ch of themeChoices) {
    const b = document.createElement('button');
    b.type = 'button';
    b.textContent = ch.label;
    b.addEventListener('click', () => {
      selectedTheme = ch.value;
      updateThemeBtnStyles();
      appStore.applyTheme(selectedTheme);
    });
    themeBtns.set(ch.value, b);
    themeGroup.appendChild(b);
  }

  // Assemble Config Pane sections
  const llmCard = document.createElement('section');
  llmCard.className = 'p-4 rounded-xl border border-line bg-paper-subtle/45 space-y-3';
  const llmSecTitle = document.createElement('h2');
  llmSecTitle.className = 'text-xs font-semibold text-ink';
  llmSecTitle.textContent = 'Anthropic 格式模型配置';

  const fBase = buildField('Base URL', '支持 Anthropic 官方地址或兼容 `/v1/messages` 的自定义网关');
  fBase.appendChild(inputBaseUrl);

  const fKey = buildField('API Key');
  const keyRow = document.createElement('div');
  keyRow.className = 'flex items-center gap-1.5';
  keyRow.append(inputApiKey, btnToggleKey, btnTestConn);
  fKey.append(keyRow, connTestStatus);

  const fModel = buildField('Model 名称');
  fModel.appendChild(inputModel);

  llmCard.append(llmSecTitle, fBase, fKey, fModel);

  const searchCard = document.createElement('section');
  searchCard.className = 'p-4 rounded-xl border border-line bg-paper-subtle/45 space-y-2.5';
  const searchSecTitle = document.createElement('h2');
  searchSecTitle.className = 'text-xs font-semibold text-ink';
  searchSecTitle.textContent = '免 Key 网页检索源配置';
  const fSearx = buildField(
    '自定义 SearXNG 实例地址（可选互备）',
    '默认内置 DuckDuckGo HTML 解析并对 cppreference / man7 / lwn / kernel.org 进行权威提权'
  );
  fSearx.appendChild(inputSearxng);
  searchCard.append(searchSecTitle, fSearx);

  const prefCard = document.createElement('section');
  prefCard.className = 'p-4 rounded-xl border border-line bg-paper-subtle/45 space-y-3';
  const prefRow = document.createElement('div');
  prefRow.className = 'flex flex-wrap items-center justify-between gap-4';
  const fTime = buildField('每日打卡刷新时刻', '到达该时间自动重置打卡并唤醒悬浮窗亮态');
  fTime.appendChild(inputResetTime);
  const fTheme = buildField('卡片外观主题');
  fTheme.appendChild(themeGroup);
  prefRow.append(fTime, fTheme);
  prefCard.appendChild(prefRow);

  const saveConfigRow = document.createElement('div');
  saveConfigRow.className = 'flex justify-end';
  const btnSaveConfig = document.createElement('button');
  btnSaveConfig.type = 'button';
  btnSaveConfig.className =
    'dc-ease px-4 py-1.5 rounded-lg bg-accent hover:bg-accent-hover text-accent-fg text-xs font-medium';
  btnSaveConfig.textContent = '保存设置';
  btnSaveConfig.addEventListener('click', async () => {
    const payload: AppSettingsDto = {
      anthropicBaseUrl: inputBaseUrl.value.trim() || 'https://api.anthropic.com',
      anthropicApiKey: inputApiKey.value.trim(),
      anthropicModel: inputModel.value.trim() || 'claude-sonnet-4-6',
      searxngBaseUrl: inputSearxng.value.trim(),
      dailyResetTime: inputResetTime.value || '13:30',
      theme: selectedTheme
    };
    try {
      currentSettings = await appStore.dispatch('settings.save', payload);
      cycleHintEl.textContent = `每日 ${currentSettings.dailyResetTime} 刷新周期`;
      flashFeedback('✓ 配置已保存并生效');
    } catch (err) {
      flashFeedback(err instanceof Error ? err.message : String(err), true);
    }
  });
  saveConfigRow.appendChild(btnSaveConfig);

  configPane.append(llmCard, searchCard, prefCard, saveConfigRow);

  // --- Tab 2: Multi-Template Prompt Pane ---
  const promptPane = document.createElement('div');
  promptPane.className = 'hidden h-full flex flex-col gap-2.5';

  const promptNote = document.createElement('p');
  promptNote.className = 'text-xs text-ink-muted leading-snug shrink-0';
  promptNote.textContent =
    '自由选择内置不同难度的抓取模板，或手动新增专属模板；每次 3×3 抓取会自动选用「当前使用中」的模板并附加去重指纹。';

  const templateStrip = document.createElement('div');
  templateStrip.className =
    'flex flex-wrap items-center gap-1.5 max-h-20 overflow-y-auto pr-1 shrink-0';

  const editorHeaderBar = document.createElement('div');
  editorHeaderBar.className =
    'flex flex-wrap items-center justify-between gap-2 px-3 py-2 rounded-xl border border-line bg-paper-subtle/55 shrink-0';

  const editorTitleGroup = document.createElement('div');
  editorTitleGroup.className = 'flex items-center gap-2 flex-1 min-w-[200px]';

  const promptNameInput = document.createElement('input');
  promptNameInput.type = 'text';
  promptNameInput.maxLength = 40;
  promptNameInput.placeholder = '输入模板名称（1～40 字符，如：C++ 日常排障实战）';
  promptNameInput.className =
    'flex-1 min-w-0 px-2.5 py-1 rounded-lg border border-line-strong bg-paper-elevated text-xs font-medium text-ink focus:outline-none focus:border-accent';

  const builtinTitleText = document.createElement('span');
  builtinTitleText.className = 'text-xs font-semibold text-ink truncate';

  const builtinReadonlyTag = document.createElement('span');
  builtinReadonlyTag.className =
    'px-1.5 py-0.5 rounded border border-line bg-paper text-[11px] text-ink-muted shrink-0';
  builtinReadonlyTag.textContent = '内置预设';

  const editorHeaderActions = document.createElement('div');
  editorHeaderActions.className = 'flex items-center gap-1.5 shrink-0';

  editorHeaderBar.append(editorTitleGroup, editorHeaderActions);

  const promptTextarea = document.createElement('textarea');
  promptTextarea.placeholder =
    '在此编写你的抓取 Prompt 模板（50～8000 字符），可点击右上角「填入规范骨架」快速生成标准格式…';
  promptTextarea.className =
    'flex-1 min-h-[180px] w-full p-3.5 rounded-xl border border-line-strong bg-paper-elevated text-xs leading-relaxed text-ink focus:outline-none focus:border-accent resize-none select-text';

  const promptFooter = document.createElement('div');
  promptFooter.className = 'flex items-center justify-between gap-2 text-xs shrink-0';
  const promptLenReadout = document.createElement('span');
  promptLenReadout.className = 'font-mono text-ink-muted';

  const promptFooterActions = document.createElement('div');
  promptFooterActions.className = 'flex items-center gap-2';

  promptFooter.append(promptLenReadout, promptFooterActions);
  promptPane.append(promptNote, templateStrip, editorHeaderBar, promptTextarea, promptFooter);

  const clearPendingDelete = () => {
    pendingDeletePromptId = null;
    window.clearTimeout(deleteConfirmTimer);
  };

  const getSelectedTemplate = (): PromptTemplateDto | undefined =>
    promptCatalog.templates.find((t) => t.id === selectedPromptId) ?? promptCatalog.templates[0];

  const updatePromptLengthReadout = () => {
    const cpLen = Array.from(draftPromptContent.trim()).length;
    promptLenReadout.textContent = `正文长度：${cpLen} / 8000 字符（需 ≥ 50）`;
    promptLenReadout.className =
      cpLen > 0 && (cpLen < 50 || cpLen > 8000)
        ? 'font-mono text-danger'
        : 'font-mono text-ink-muted';
  };

  promptNameInput.addEventListener('input', () => {
    draftPromptName = promptNameInput.value;
  });

  promptTextarea.addEventListener('input', () => {
    draftPromptContent = promptTextarea.value;
    updatePromptLengthReadout();
  });

  const applyCatalogSnapshot = (nextCatalog: PromptCatalogDto, preferredSelectId?: string) => {
    promptCatalog = nextCatalog;
    isCreatingPrompt = false;
    clearPendingDelete();

    const targetId = preferredSelectId ?? selectedPromptId;
    const matched =
      nextCatalog.templates.find((t) => t.id === targetId) ??
      nextCatalog.templates.find((t) => t.id === nextCatalog.activeId) ??
      nextCatalog.templates[0];

    if (matched) {
      selectedPromptId = matched.id;
      draftPromptName = matched.name;
      draftPromptContent = matched.content;
    } else {
      selectedPromptId = nextCatalog.activeId;
      draftPromptName = '';
      draftPromptContent = '';
    }
    renderPromptPane();
  };

  const enterCreatePromptMode = (prefillName = '', prefillContent = '') => {
    clearPendingDelete();
    isCreatingPrompt = true;
    draftPromptName = prefillName;
    draftPromptContent = prefillContent;
    renderPromptPane();
    promptNameInput.focus();
  };

  const handleSelectActiveTemplate = async (id: string) => {
    try {
      const updated = await appStore.dispatch('prompt.select', { id });
      applyCatalogSnapshot(updated, id);
      const chosen = updated.templates.find((t) => t.id === updated.activeId);
      flashFeedback(`✓ 已切换当前抓取模板为「${chosen?.name ?? id}」`);
    } catch (err) {
      flashFeedback(err instanceof Error ? err.message : String(err), true);
    }
  };

  const handleCreateTemplate = async () => {
    try {
      const prevIds = new Set(promptCatalog.templates.map((t) => t.id));
      const updated = await appStore.dispatch('prompt.create', {
        name: draftPromptName,
        content: draftPromptContent,
        setActive: true
      });
      const created = updated.templates.find((t) => !prevIds.has(t.id));
      applyCatalogSnapshot(updated, created?.id ?? updated.activeId);
      flashFeedback(`✓ 已新增并启用模板「${created?.name ?? draftPromptName.trim()}」`);
    } catch (err) {
      flashFeedback(err instanceof Error ? err.message : String(err), true);
    }
  };

  const handleUpdateTemplate = async (id: string) => {
    try {
      const updated = await appStore.dispatch('prompt.update', {
        id,
        name: draftPromptName,
        content: draftPromptContent
      });
      applyCatalogSnapshot(updated, id);
      flashFeedback('✓ 自定义 Prompt 模板修改已保存');
    } catch (err) {
      flashFeedback(err instanceof Error ? err.message : String(err), true);
    }
  };

  const handleDeleteTemplate = async (tpl: PromptTemplateDto) => {
    if (pendingDeletePromptId !== tpl.id) {
      pendingDeletePromptId = tpl.id;
      renderPromptPane();
      window.clearTimeout(deleteConfirmTimer);
      deleteConfirmTimer = window.setTimeout(() => {
        pendingDeletePromptId = null;
        renderPromptPane();
      }, 3000);
      return;
    }

    try {
      const updated = await appStore.dispatch('prompt.delete', { id: tpl.id });
      applyCatalogSnapshot(updated, updated.activeId);
      flashFeedback(`✓ 已删除自定义模板「${tpl.name}」`);
    } catch (err) {
      clearPendingDelete();
      renderPromptPane();
      flashFeedback(err instanceof Error ? err.message : String(err), true);
    }
  };

  const renderPromptPane = () => {
    // 1. Render top template selector strip
    templateStrip.replaceChildren();
    for (const tpl of promptCatalog.templates) {
      const isSelected = !isCreatingPrompt && tpl.id === selectedPromptId;
      const isActive = tpl.id === promptCatalog.activeId;

      const pillBtn = document.createElement('button');
      pillBtn.type = 'button';
      pillBtn.className = isSelected
        ? 'dc-ease inline-flex items-center gap-1.5 px-2.5 py-1 rounded-lg border border-accent bg-accent-soft/60 text-xs font-semibold text-ink shadow-sm max-w-[240px]'
        : 'dc-ease inline-flex items-center gap-1.5 px-2.5 py-1 rounded-lg border border-line bg-paper-subtle/70 hover:border-line-strong text-xs text-ink-muted hover:text-ink max-w-[240px]';

      if (isActive) {
        const dot = document.createElement('span');
        dot.className = 'w-2 h-2 rounded-full bg-sagedot shrink-0';
        dot.title = '当前生效模板';
        pillBtn.appendChild(dot);
      }

      const nameSpan = document.createElement('span');
      nameSpan.className = 'truncate';
      nameSpan.textContent = tpl.name;
      pillBtn.appendChild(nameSpan);

      if (tpl.isBuiltin) {
        const tag = document.createElement('span');
        tag.className = 'text-[10px] px-1 rounded bg-paper text-ink-faint shrink-0';
        tag.textContent = '内置';
        pillBtn.appendChild(tag);
      }

      pillBtn.addEventListener('click', () => {
        clearPendingDelete();
        isCreatingPrompt = false;
        selectedPromptId = tpl.id;
        draftPromptName = tpl.name;
        draftPromptContent = tpl.content;
        renderPromptPane();
      });

      templateStrip.appendChild(pillBtn);
    }

    const btnNewTpl = document.createElement('button');
    btnNewTpl.type = 'button';
    btnNewTpl.className = isCreatingPrompt
      ? 'dc-ease inline-flex items-center gap-1 px-2.5 py-1 rounded-lg border border-accent bg-accent text-accent-fg text-xs font-medium shadow-sm'
      : 'dc-ease inline-flex items-center gap-1 px-2.5 py-1 rounded-lg border border-dashed border-line-strong hover:border-accent text-xs font-medium text-accent bg-paper';
    btnNewTpl.appendChild(createSvgIcon(ICONS.plus, 'w-3.5 h-3.5'));
    const newSpan = document.createElement('span');
    newSpan.textContent = '新建模板';
    btnNewTpl.appendChild(newSpan);
    btnNewTpl.addEventListener('click', () => {
      if (!isCreatingPrompt) {
        enterCreatePromptMode('', '');
      }
    });
    templateStrip.appendChild(btnNewTpl);

    // 2. Render editor header, textarea, and footer actions
    editorTitleGroup.replaceChildren();
    editorHeaderActions.replaceChildren();
    promptFooterActions.replaceChildren();

    const currentTpl = getSelectedTemplate();

    if (isCreatingPrompt) {
      const nameLbl = document.createElement('span');
      nameLbl.className = 'text-xs font-medium text-ink-muted shrink-0';
      nameLbl.textContent = '新模板名';
      promptNameInput.value = draftPromptName;
      editorTitleGroup.append(nameLbl, promptNameInput);

      const btnFillSkeleton = document.createElement('button');
      btnFillSkeleton.type = 'button';
      btnFillSkeleton.className =
        'dc-ease px-2.5 py-1 rounded-md border border-line-strong bg-paper hover:border-accent text-xs text-ink-muted hover:text-ink';
      btnFillSkeleton.textContent = '填入规范骨架';
      btnFillSkeleton.addEventListener('click', () => {
        draftPromptContent = PROMPT_SKELETON_TEMPLATE;
        promptTextarea.value = draftPromptContent;
        updatePromptLengthReadout();
        promptTextarea.focus();
      });
      editorHeaderActions.appendChild(btnFillSkeleton);

      promptTextarea.readOnly = false;
      promptTextarea.value = draftPromptContent;
      promptTextarea.className =
        'flex-1 min-h-[180px] w-full p-3.5 rounded-xl border border-line-strong bg-paper-elevated text-xs leading-relaxed text-ink focus:outline-none focus:border-accent resize-none select-text';

      const btnCancelCreate = document.createElement('button');
      btnCancelCreate.type = 'button';
      btnCancelCreate.className =
        'dc-ease px-3 py-1.5 rounded-lg border border-line-strong bg-paper-subtle hover:border-accent text-ink';
      btnCancelCreate.textContent = '取消';
      btnCancelCreate.addEventListener('click', () => {
        applyCatalogSnapshot(promptCatalog, promptCatalog.activeId);
      });

      const btnConfirmCreate = document.createElement('button');
      btnConfirmCreate.type = 'button';
      btnConfirmCreate.className =
        'dc-ease px-4 py-1.5 rounded-lg bg-accent hover:bg-accent-hover text-accent-fg font-medium';
      btnConfirmCreate.textContent = '保存并启用';
      btnConfirmCreate.addEventListener('click', () => {
        void handleCreateTemplate();
      });

      promptFooterActions.append(btnCancelCreate, btnConfirmCreate);
    } else if (currentTpl) {
      const isActive = currentTpl.id === promptCatalog.activeId;

      if (currentTpl.isBuiltin) {
        builtinTitleText.textContent = currentTpl.name;
        editorTitleGroup.append(builtinTitleText, builtinReadonlyTag);
      } else {
        const nameLbl = document.createElement('span');
        nameLbl.className = 'text-xs font-medium text-ink-muted shrink-0';
        nameLbl.textContent = '模板名称';
        promptNameInput.value = draftPromptName;
        editorTitleGroup.append(nameLbl, promptNameInput);
      }

      if (isActive) {
        const activeBadge = document.createElement('span');
        activeBadge.className =
          'inline-flex items-center gap-1 px-2.5 py-1 rounded-md bg-sagedot/15 text-sagedot font-medium text-xs';
        activeBadge.appendChild(createSvgIcon(ICONS.check, 'w-3.5 h-3.5'));
        const txt = document.createElement('span');
        txt.textContent = '当前使用中';
        activeBadge.appendChild(txt);
        editorHeaderActions.appendChild(activeBadge);
      } else {
        const btnActivate = document.createElement('button');
        btnActivate.type = 'button';
        btnActivate.className =
          'dc-ease px-2.5 py-1 rounded-md bg-accent hover:bg-accent-hover text-accent-fg font-medium text-xs';
        btnActivate.textContent = '设为当前使用';
        btnActivate.addEventListener('click', () => {
          void handleSelectActiveTemplate(currentTpl.id);
        });
        editorHeaderActions.appendChild(btnActivate);
      }

      const btnDuplicate = document.createElement('button');
      btnDuplicate.type = 'button';
      btnDuplicate.className =
        'dc-ease inline-flex items-center gap-1 px-2.5 py-1 rounded-md border border-line-strong bg-paper hover:border-accent text-xs text-ink';
      btnDuplicate.appendChild(createSvgIcon(ICONS.copy, 'w-3 h-3 text-ink-muted'));
      const dupTxt = document.createElement('span');
      dupTxt.textContent = '基于此模板新建';
      btnDuplicate.appendChild(dupTxt);
      btnDuplicate.addEventListener('click', () => {
        const baseName = currentTpl.name.replace(/（.*?）$/, '').slice(0, 32);
        enterCreatePromptMode(`${baseName} · 自定义`, currentTpl.content);
      });
      editorHeaderActions.appendChild(btnDuplicate);

      if (!currentTpl.isBuiltin) {
        const isConfirmingDel = pendingDeletePromptId === currentTpl.id;
        const btnDelete = document.createElement('button');
        btnDelete.type = 'button';
        btnDelete.className = isConfirmingDel
          ? 'dc-ease inline-flex items-center gap-1 px-2.5 py-1 rounded-md bg-danger text-white text-xs font-medium'
          : 'dc-ease inline-flex items-center gap-1 px-2 py-1 rounded-md border border-line hover:border-danger text-xs text-ink-muted hover:text-danger';
        btnDelete.appendChild(createSvgIcon(ICONS.trash, 'w-3 h-3'));
        const delTxt = document.createElement('span');
        delTxt.textContent = isConfirmingDel ? '确认删除？' : '删除';
        btnDelete.appendChild(delTxt);
        btnDelete.addEventListener('click', () => {
          void handleDeleteTemplate(currentTpl);
        });
        editorHeaderActions.appendChild(btnDelete);
      }

      promptTextarea.readOnly = currentTpl.isBuiltin;
      promptTextarea.value = draftPromptContent;
      promptTextarea.className = currentTpl.isBuiltin
        ? 'flex-1 min-h-[180px] w-full p-3.5 rounded-xl border border-line bg-paper-subtle/40 text-xs leading-relaxed text-ink/90 focus:outline-none resize-none select-text'
        : 'flex-1 min-h-[180px] w-full p-3.5 rounded-xl border border-line-strong bg-paper-elevated text-xs leading-relaxed text-ink focus:outline-none focus:border-accent resize-none select-text';

      if (currentTpl.isBuiltin) {
        const readonlyHint = document.createElement('span');
        readonlyHint.className = 'text-ink-muted';
        readonlyHint.textContent = '内置模板只读 · 可点「基于此模板新建」或「+ 新建模板」定制';
        promptFooterActions.appendChild(readonlyHint);
      } else {
        const btnSaveEdit = document.createElement('button');
        btnSaveEdit.type = 'button';
        btnSaveEdit.className =
          'dc-ease px-4 py-1.5 rounded-lg bg-accent hover:bg-accent-hover text-accent-fg font-medium';
        btnSaveEdit.textContent = '保存修改';
        btnSaveEdit.addEventListener('click', () => {
          void handleUpdateTemplate(currentTpl.id);
        });
        promptFooterActions.appendChild(btnSaveEdit);
      }
    }

    updatePromptLengthReadout();
  };

  // --- Tab 3: Footprint & Buffer Pane ---
  const footprintPane = document.createElement('div');
  footprintPane.className = 'hidden space-y-4';

  const statsGrid = document.createElement('div');
  statsGrid.className = 'grid grid-cols-3 gap-3';

  const createMetricCard = (title: string) => {
    const box = document.createElement('div');
    box.className = 'p-3.5 rounded-xl border border-line bg-paper-subtle/50 space-y-1';
    const t = document.createElement('div');
    t.className = 'text-xs text-ink-muted';
    t.textContent = title;
    const val = document.createElement('div');
    val.className = 'text-base font-semibold text-ink font-mono';
    const sub = document.createElement('div');
    sub.className = 'text-xs text-ink-muted';
    box.append(t, val, sub);
    return { box, val, sub };
  };

  const mStreak = createMetricCard('累计打卡周期');
  const mLearned = createMetricCard('已沉淀知识点');
  const mBuffer = createMetricCard('待推送缓冲槽');

  const btnManualRefill = document.createElement('button');
  btnManualRefill.type = 'button';
  btnManualRefill.className =
    'dc-ease mt-1 inline-flex items-center gap-1 px-2 py-0.5 rounded border border-line-strong bg-paper-elevated hover:border-accent text-xs text-ink disabled:opacity-55 disabled:cursor-not-allowed';
  const refillIcon = createSvgIcon(ICONS.refresh, 'w-3 h-3');
  btnManualRefill.append(refillIcon);
  const refillBtnText = document.createElement('span');
  refillBtnText.textContent = '后台补充一批';
  btnManualRefill.appendChild(refillBtnText);
  btnManualRefill.addEventListener('click', async () => {
    if (btnManualRefill.disabled) return;
    await appStore.dispatch('buffer.triggerReplenish', {});
    flashFeedback('已启动后台抓取管线（约 20~30 秒完成入库）');
  });
  mBuffer.box.appendChild(btnManualRefill);

  statsGrid.append(mStreak.box, mLearned.box, mBuffer.box);

  // Filter bar
  const filterRow = document.createElement('div');
  filterRow.className = 'flex flex-wrap items-center gap-2';

  const searchInput = document.createElement('input');
  searchInput.type = 'search';
  searchInput.placeholder = '检索已学标题、机制或关键字…';
  searchInput.className =
    'flex-1 min-w-[180px] px-3 py-1.5 rounded-lg border border-line-strong bg-paper-elevated text-xs text-ink focus:outline-none focus:border-accent';

  const domainSelect = document.createElement('select');
  domainSelect.className =
    'px-2.5 py-1.5 rounded-lg border border-line-strong bg-paper-elevated text-xs text-ink';
  for (const [val, text] of [
    ['all', '全部领域'],
    ['c++', 'C++ 方向'],
    ['linux', 'Linux 方向']
  ]) {
    const opt = document.createElement('option');
    opt.value = val;
    opt.textContent = text;
    domainSelect.appendChild(opt);
  }

  const reasonSelect = document.createElement('select');
  reasonSelect.className =
    'px-2.5 py-1.5 rounded-lg border border-line-strong bg-paper-elevated text-xs text-ink';
  for (const [val, text] of [
    ['all', '全部类型'],
    ['checked_in', '打卡已学'],
    ['marked_known', '标记已学过']
  ]) {
    const opt = document.createElement('option');
    opt.value = val;
    opt.textContent = text;
    reasonSelect.appendChild(opt);
  }

  const reloadHistory = async () => {
    historyItems = await appStore.dispatch('history.list', {
      query: historyQuery,
      domain: historyDomain,
      reason: historyReason
    });
    renderHistoryList();
  };

  searchInput.addEventListener('input', () => {
    historyQuery = searchInput.value;
    void reloadHistory();
  });
  domainSelect.addEventListener('change', () => {
    historyDomain = domainSelect.value;
    void reloadHistory();
  });
  reasonSelect.addEventListener('change', () => {
    historyReason = reasonSelect.value;
    void reloadHistory();
  });

  filterRow.append(searchInput, domainSelect, reasonSelect);

  const historyListBox = document.createElement('div');
  historyListBox.className = 'space-y-2';

  const renderHistoryList = () => {
    historyListBox.replaceChildren();
    if (historyItems.length === 0) {
      const empty = document.createElement('div');
      empty.className =
        'py-10 text-center rounded-xl border border-dashed border-line text-xs text-ink-muted';
      empty.textContent = '暂无匹配的已学足迹。在卡片上点击「打卡」「再来一个」或「已学过」后会沉淀在此。';
      historyListBox.appendChild(empty);
      return;
    }

    for (const item of historyItems) {
      const rowCard = document.createElement('div');
      rowCard.className =
        'rounded-xl border border-line bg-paper-elevated p-3 space-y-2 dc-ease hover:border-line-strong';

      const topLine = document.createElement('div');
      topLine.className = 'flex items-start justify-between gap-2 cursor-pointer';

      const titleSide = document.createElement('div');
      titleSide.className = 'space-y-1 min-w-0';
      const metaBadges = document.createElement('div');
      metaBadges.className = 'flex items-center gap-1.5 text-xs';

      const dTag = document.createElement('span');
      dTag.className = 'px-2 py-0.5 rounded bg-paper-subtle text-ink font-medium';
      dTag.textContent = item.card.domain;

      const rTag = document.createElement('span');
      rTag.className =
        item.reason === 'checked_in'
          ? 'px-1.5 py-0.5 rounded bg-accent-soft text-accent font-medium'
          : 'px-1.5 py-0.5 rounded border border-line text-ink-muted';
      rTag.textContent = item.reason === 'checked_in' ? '打卡已学' : '已学过';

      const tSpan = document.createElement('span');
      tSpan.className = 'text-ink-faint font-mono';
      tSpan.textContent = formatConsumedTime(item.consumedAt);

      metaBadges.append(dTag, rTag, tSpan);

      const qTitle = document.createElement('div');
      qTitle.className = 'text-xs font-semibold text-ink leading-snug';
      qTitle.textContent = item.card.title;

      titleSide.append(metaBadges, qTitle);

      const expandHint = document.createElement('span');
      expandHint.className = 'text-xs text-ink-muted shrink-0';
      const isExpanded = expandedHistoryIds.has(item.card.id);
      expandHint.textContent = isExpanded ? '收起' : '查看';

      topLine.append(titleSide, expandHint);
      topLine.addEventListener('click', () => {
        if (expandedHistoryIds.has(item.card.id)) {
          expandedHistoryIds.delete(item.card.id);
        } else {
          expandedHistoryIds.add(item.card.id);
        }
        renderHistoryList();
      });

      rowCard.appendChild(topLine);

      if (isExpanded) {
        const detail = document.createElement('div');
        detail.className = 'pt-2 border-t border-line space-y-2 select-text';
        const pBody = document.createElement('p');
        pBody.className = 'text-xs leading-relaxed text-ink opacity-90';
        renderSafeCardBody(pBody, item.card.body);

        const bottomActions = document.createElement('div');
        bottomActions.className = 'flex items-center justify-between text-xs';

        const srcGroup = document.createElement('div');
        if (item.card.sourceUrl) {
          const link = document.createElement('a');
          link.href = item.card.sourceUrl;
          link.target = '_blank';
          link.rel = 'noreferrer';
          link.className = 'inline-flex items-center gap-1 text-accent hover:underline';
          link.textContent = '参考权威文档';
          link.appendChild(createSvgIcon(ICONS.externalLink, 'w-3 h-3'));
          srcGroup.appendChild(link);
        }

        const btnRestore = document.createElement('button');
        btnRestore.type = 'button';
        btnRestore.className =
          'dc-ease px-2.5 py-1 rounded-md border border-line hover:border-accent text-ink-muted hover:text-ink';
        btnRestore.textContent = '移出已掌握（放回待读槽首）';
        btnRestore.addEventListener('click', async (e) => {
          e.stopPropagation();
          await appStore.dispatch('history.restoreCard', { cardId: item.card.id });
          expandedHistoryIds.delete(item.card.id);
          await reloadHistory();
          flashFeedback('已将该卡片移回待推送缓冲槽队首');
        });

        bottomActions.append(srcGroup, btnRestore);
        detail.append(pBody, bottomActions);
        rowCard.appendChild(detail);
      }

      historyListBox.appendChild(rowCard);
    }
  };

  footprintPane.append(statsGrid, filterRow, historyListBox);
  bodyPane.append(configPane, promptPane, footprintPane);

  const switchTab = (tab: SettingsTabId) => {
    activeTab = tab;
    for (const [id, btn] of navButtons.entries()) {
      if (id === tab) {
        btn.className =
          'dc-ease w-full px-3 py-2 rounded-xl text-xs font-semibold flex items-center gap-2 text-left bg-paper-elevated text-accent shadow-sm';
      } else {
        btn.className =
          'dc-ease w-full px-3 py-2 rounded-xl text-xs font-medium flex items-center gap-2 text-left text-ink-muted hover:text-ink hover:bg-paper/60';
      }
    }

    configPane.classList.toggle('hidden', tab !== 'config');
    promptPane.classList.toggle('hidden', tab !== 'prompt');
    footprintPane.classList.toggle('hidden', tab !== 'footprint');

    if (tab === 'config') {
      headerTitle.textContent = '接口与偏好设置';
    } else if (tab === 'prompt') {
      headerTitle.textContent = '抓取 Prompt 模板管理与难度切换';
    } else {
      headerTitle.textContent = '已学足迹与 3×3 缓冲槽概览';
      void reloadHistory();
    }
  };

  const syncInitialData = async () => {
    const [cfgOutcome, catalogOutcome] = await Promise.allSettled([
      appStore.dispatch('settings.get', {}),
      appStore.dispatch('prompt.getCatalog', {})
    ]);

    if (cfgOutcome.status === 'fulfilled') {
      const cfg = cfgOutcome.value;
      currentSettings = cfg;
      inputBaseUrl.value = cfg.anthropicBaseUrl;
      inputApiKey.value = cfg.anthropicApiKey;
      inputModel.value = cfg.anthropicModel;
      inputSearxng.value = cfg.searxngBaseUrl;
      inputResetTime.value = cfg.dailyResetTime || '13:30';
      selectedTheme = cfg.theme;
      updateThemeBtnStyles();
      cycleHintEl.textContent = `每日 ${cfg.dailyResetTime || '13:30'} 刷新周期`;
    } else {
      const reason = cfgOutcome.reason;
      flashFeedback(reason instanceof Error ? reason.message : String(reason), true);
    }

    if (catalogOutcome.status === 'fulfilled') {
      const catalog = catalogOutcome.value;
      applyCatalogSnapshot(catalog, catalog.activeId);
    } else {
      const reason = catalogOutcome.reason;
      flashFeedback(reason instanceof Error ? reason.message : String(reason), true);
    }
  };

  const renderSnapshotMetrics = (snap: ShellSnapshot) => {
    mStreak.val.textContent = `${snap.streakDays} 天`;
    mStreak.sub.textContent = snap.checkedInToday ? '今日周期已完成打卡' : '今日周期尚未打卡';

    mLearned.val.textContent = `${snap.learnedTotalCount} 张`;
    mLearned.sub.textContent = '永久注入去重指纹库';

    mBuffer.val.textContent = `${snap.bufferedCount} 张`;
    btnManualRefill.disabled = snap.isReplenishing;
    refillBtnText.textContent = snap.isReplenishing ? '正在抓取合成…' : '后台补充一批';

    if (snap.isReplenishing) {
      mBuffer.sub.className = 'text-xs text-amberdot font-medium';
      mBuffer.sub.textContent = snap.replenishStage || '后台正在静默抓取补充…';
    } else if (snap.lastSyncError) {
      mBuffer.sub.className = 'text-xs text-danger';
      mBuffer.sub.textContent = `上次抓取异常：${snap.lastSyncError}`;
    } else {
      mBuffer.sub.className = 'text-xs text-ink-muted';
      mBuffer.sub.textContent =
        snap.bufferedCount >= 9 ? '满足 ≥9 张零延迟水位' : '低于 9 张水位，可点击下方补充';
    }

    if (activeTab === 'footprint') {
      void reloadHistory();
    }
  };

  renderPromptPane();
  switchTab(activeTab);
  void syncInitialData();
  const unsubSnap = appStore.subscribe(renderSnapshotMetrics);
  const unsubTab = appStore.onOpenSettingsTab((tab) => switchTab(tab));

  return () => {
    window.clearTimeout(feedbackTimer);
    clearPendingDelete();
    unsubSnap();
    unsubTab();
  };
}

export function mountSettingsSurfacePage(root: HTMLElement, tab?: SettingsTabId): () => void {
  document.body.classList.remove('surface-transparent');
  root.replaceChildren();
  const page = document.createElement('div');
  page.className = 'w-screen h-screen bg-paper [&>*]:!rounded-none [&>*]:!border-0';
  root.appendChild(page);
  return mountSettingsWidget(page, { initialTab: tab });
}
