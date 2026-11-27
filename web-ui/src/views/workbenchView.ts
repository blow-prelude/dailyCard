import type { SettingsTabId, ShellSnapshot } from '@/contracts/ipc';
import { appStore } from '@/store/appStore';
import { createSvgIcon, ICONS } from '@/utils/dom';
import { mountPillWidget } from './pillView';
import { mountCardWidget } from './cardView';
import { mountSettingsWidget } from './settingsView';

export function mountWorkbenchPage(root: HTMLElement): () => void {
  document.body.classList.remove('surface-transparent');
  root.replaceChildren();

  const page = document.createElement('div');
  page.className = 'min-h-screen dc-workbench-canvas text-ink flex flex-col';

  // 1. Simulated OS Top Panel + Developer Surface Switcher
  const topBar = document.createElement('header');
  topBar.className =
    'h-10 px-4 border-b border-line bg-paper/90 backdrop-blur-sm flex items-center justify-between gap-3 text-xs select-none z-30';

  const leftTools = document.createElement('div');
  leftTools.className = 'flex items-center gap-2.5 flex-wrap';

  const titleBadge = document.createElement('span');
  titleBadge.className = 'font-semibold text-ink flex items-center gap-1.5';
  titleBadge.appendChild(createSvgIcon(ICONS.trayCard, 'w-4 h-4 text-accent'));
  const titleText = document.createElement('span');
  titleText.textContent = 'DailyCard 桌面全景预览台';
  titleBadge.appendChild(titleText);

  const routeLinks = document.createElement('div');
  routeLinks.className =
    'hidden sm:inline-flex items-center gap-1 px-2 py-0.5 rounded-md border border-line bg-paper-subtle text-ink-muted';
  const routeLabel = document.createElement('span');
  routeLabel.textContent = '独立窗口路由：';
  routeLinks.appendChild(routeLabel);

  for (const [hash, name] of [
    ['#/pill', '悬浮窗'],
    ['#/card', '卡片窗'],
    ['#/settings', '设置窗']
  ]) {
    const a = document.createElement('a');
    a.href = hash;
    a.target = '_blank';
    a.className = 'px-1.5 py-0.5 rounded hover:bg-paper hover:text-accent dc-ease';
    a.textContent = name;
    routeLinks.appendChild(a);
  }

  leftTools.append(titleBadge, routeLinks);

  const rightTray = document.createElement('div');
  rightTray.className = 'flex items-center gap-2';

  const btnSimRollover = document.createElement('button');
  btnSimRollover.type = 'button';
  btnSimRollover.className =
    'dc-ease px-2.5 py-1 rounded-md border border-line bg-paper-subtle hover:border-accent text-ink-muted hover:text-ink';
  btnSimRollover.textContent = '模拟每日 13:30 刷新';

  const btnResetDemo = document.createElement('button');
  btnResetDemo.type = 'button';
  btnResetDemo.className =
    'dc-ease px-2.5 py-1 rounded-md border border-line bg-paper-subtle hover:border-accent text-ink-muted hover:text-ink';
  btnResetDemo.textContent = '重置演示';

  const btnThemeSwitch = document.createElement('button');
  btnThemeSwitch.type = 'button';
  btnThemeSwitch.title = '切换暖纸日间 / 静夜暖炭主题';
  btnThemeSwitch.className =
    'dc-ease w-7 h-7 rounded-md border border-line bg-paper-subtle hover:border-accent flex items-center justify-center text-ink';

  // System Tray Dropdown in simulated desktop bar
  const trayContainer = document.createElement('div');
  trayContainer.className = 'relative';

  const btnTray = document.createElement('button');
  btnTray.type = 'button';
  btnTray.className =
    'dc-ease px-2.5 py-1 rounded-md border border-line-strong bg-paper-elevated hover:border-accent flex items-center gap-1.5 font-medium text-ink';
  btnTray.appendChild(createSvgIcon(ICONS.trayCard, 'w-3.5 h-3.5 text-accent'));
  const trayLabel = document.createElement('span');
  trayLabel.textContent = '系统托盘';
  btnTray.appendChild(trayLabel);

  const trayTooltip = document.createElement('div');
  trayTooltip.className =
    'hidden absolute right-0 top-9 whitespace-nowrap px-3 py-1.5 rounded-xl bg-paper-elevated border border-accent dc-card-shadow text-xs text-ink z-40';
  trayTooltip.textContent = '悬浮窗已收纳至托盘 · 点击托盘可唤回';

  const trayMenu = document.createElement('div');
  trayMenu.className =
    'hidden absolute right-0 top-9 w-52 py-1.5 rounded-xl bg-paper-elevated border border-line-strong dc-card-shadow text-xs z-50';

  const makeTrayItem = (label: string, onClick: () => void) => {
    const item = document.createElement('button');
    item.type = 'button';
    item.className =
      'w-full px-3.5 py-1.5 text-left text-ink hover:bg-paper-subtle dc-ease flex items-center justify-between';
    item.textContent = label;
    item.addEventListener('click', () => {
      trayMenu.classList.add('hidden');
      onClick();
    });
    return item;
  };

  const menuOpenCard = makeTrayItem('打开今日卡片', () => {
    void appStore.dispatch('shell.restoreFromTray', { openCard: true });
  });
  const menuTogglePill = makeTrayItem('显示 / 隐藏桌面悬浮窗', () => {
    const snap = appStore.currentSnapshot;
    if (snap?.minimizedToTray) {
      void appStore.dispatch('shell.restoreFromTray', {});
    } else {
      void appStore.dispatch('shell.minimizeToTray', {});
    }
  });
  const menuDivider = document.createElement('div');
  menuDivider.className = 'my-1 border-t border-line';
  const menuBufferInfo = makeTrayItem('足迹与缓冲槽（9 张）', () => {
    openSettingsModal('footprint');
  });
  const menuSettings = makeTrayItem('LLM 接口与 Prompt 设置', () => {
    openSettingsModal('config');
  });

  trayMenu.append(menuOpenCard, menuTogglePill, menuDivider, menuBufferInfo, menuSettings);
  trayContainer.append(btnTray, trayTooltip, trayMenu);

  const clockEl = document.createElement('span');
  clockEl.className = 'font-mono text-ink-muted pl-1';
  clockEl.textContent = '13:35';

  rightTray.append(btnSimRollover, btnResetDemo, btnThemeSwitch, trayContainer, clockEl);
  topBar.append(leftTools, rightTray);

  // 2. Simulated Desktop Workspace Canvas
  const desktopArea = document.createElement('main');
  desktopArea.className = 'relative flex-1 overflow-hidden p-6';

  // Subtle bottom-left status HUD on desktop
  const desktopHud = document.createElement('div');
  desktopHud.className =
    'absolute left-5 bottom-5 max-w-md p-3.5 rounded-2xl border border-line bg-paper/85 backdrop-blur-sm text-xs space-y-1.5 select-none';
  const hudTitle = document.createElement('div');
  hudTitle.className = 'font-semibold text-ink flex items-center justify-between gap-4';
  const hudStatusSpan = document.createElement('span');
  const btnOpenFootprintQuick = document.createElement('button');
  btnOpenFootprintQuick.type = 'button';
  btnOpenFootprintQuick.className = 'text-accent hover:underline font-medium';
  btnOpenFootprintQuick.textContent = '打开设置 / 缓冲槽面板 →';
  hudTitle.append(hudStatusSpan, btnOpenFootprintQuick);

  const hudDesc = document.createElement('p');
  hudDesc.className = 'text-ink-muted leading-relaxed';
  hudDesc.textContent =
    '右上角悬浮窗可自由拖拽，打卡后自动降噪变暗（45% 不透明度），点击右侧「—」可最小化收纳至顶部系统托盘。';
  desktopHud.append(hudTitle, hudDesc);

  // Toast message pill
  const toastEl = document.createElement('div');
  toastEl.className =
    'pointer-events-none opacity-0 translate-y-2 dc-ease fixed left-1/2 -translate-x-1/2 bottom-6 px-4 py-1.5 rounded-full border border-line-strong bg-paper-elevated dc-pill-shadow text-xs text-ink z-50';

  let toastTimer: number | undefined;
  const showToast = (msg: string) => {
    toastEl.textContent = msg;
    toastEl.classList.remove('opacity-0', 'translate-y-2');
    toastEl.classList.add('opacity-100', 'translate-y-0');
    window.clearTimeout(toastTimer);
    toastTimer = window.setTimeout(() => {
      toastEl.classList.add('opacity-0', 'translate-y-2');
      toastEl.classList.remove('opacity-100', 'translate-y-0');
    }, 2200);
  };

  // Top-Right Floating Pill Container (Draggable within desktopArea)
  let pillOffsetRight = 24;
  let pillOffsetTop = 20;

  const pillAnchor = document.createElement('div');
  pillAnchor.className = 'absolute z-20 dc-ease';
  pillAnchor.style.right = `${pillOffsetRight}px`;
  pillAnchor.style.top = `${pillOffsetTop}px`;

  // Knowledge Card Popover Container (Anchored cleanly beneath Pill)
  const cardAnchor = document.createElement('div');
  cardAnchor.className = 'absolute z-20 w-[calc(100%-2rem)] max-w-[436px] dc-ease';
  cardAnchor.style.right = `${pillOffsetRight}px`;
  cardAnchor.style.top = `${pillOffsetTop + 48}px`;

  const syncSurfacePositions = () => {
    pillAnchor.style.right = `${pillOffsetRight}px`;
    pillAnchor.style.top = `${pillOffsetTop}px`;
    cardAnchor.style.right = `${Math.max(16, pillOffsetRight)}px`;
    cardAnchor.style.top = `${pillOffsetTop + 50}px`;
  };

  // Settings Modal Window inside Desktop Stage
  const settingsBackdrop = document.createElement('div');
  settingsBackdrop.className =
    'hidden fixed inset-0 bg-black/25 backdrop-blur-[1px] z-40 items-center justify-center p-4';
  const settingsWindow = document.createElement('div');
  settingsWindow.className = 'w-full max-w-[760px] h-[520px] max-h-[88vh] dc-card-shadow rounded-card';
  settingsBackdrop.appendChild(settingsWindow);

  let cleanupSettingsInner: (() => void) | null = null;
  const openSettingsModal = (tab: SettingsTabId = 'config') => {
    cleanupSettingsInner?.();
    settingsBackdrop.classList.remove('hidden');
    settingsBackdrop.classList.add('flex');
    cleanupSettingsInner = mountSettingsWidget(settingsWindow, {
      initialTab: tab,
      showCloseButton: true,
      onClose: () => {
        settingsBackdrop.classList.add('hidden');
        settingsBackdrop.classList.remove('flex');
      }
    });
  };

  settingsBackdrop.addEventListener('click', (e) => {
    if (e.target === settingsBackdrop) {
      settingsBackdrop.classList.add('hidden');
      settingsBackdrop.classList.remove('flex');
    }
  });

  btnOpenFootprintQuick.addEventListener('click', () => openSettingsModal('footprint'));

  const cleanupPill = mountPillWidget(pillAnchor, {
    onDragDelta: (dx, dy) => {
      // Disable transition temporarily during live pointer drag
      pillAnchor.classList.remove('dc-ease');
      cardAnchor.classList.remove('dc-ease');
      pillOffsetRight = Math.max(12, pillOffsetRight - dx);
      pillOffsetTop = Math.max(12, pillOffsetTop + dy);
      syncSurfacePositions();
    },
    onOpenSettingsRequested: () => openSettingsModal('config')
  });

  pillAnchor.addEventListener('pointerup', () => {
    pillAnchor.classList.add('dc-ease');
    cardAnchor.classList.add('dc-ease');
  });

  const cleanupCard = mountCardWidget(cardAnchor, {
    onOpenSettingsRequested: () => openSettingsModal('config'),
    onCardActionFeedback: (msg) => showToast(msg)
  });

  // Top bar actions
  btnTray.addEventListener('click', (e) => {
    e.stopPropagation();
    trayTooltip.classList.add('hidden');
    trayMenu.classList.toggle('hidden');
  });

  desktopArea.addEventListener('click', (e) => {
    if (e.target === desktopArea) {
      trayMenu.classList.add('hidden');
      if (appStore.currentSnapshot?.cardVisible) {
        void appStore.dispatch('shell.hideCard', {});
      }
    }
  });

  btnSimRollover.addEventListener('click', async () => {
    const snap = await appStore.dispatch('debug.simulateNextCycle', {});
    clockEl.textContent = snap.dailyResetTime || '13:30';
    showToast(`已到达每日 ${snap.dailyResetTime} 刷新点：悬浮窗自动唤醒为未打卡亮态`);
  });

  btnResetDemo.addEventListener('click', async () => {
    pillOffsetRight = 24;
    pillOffsetTop = 20;
    syncSurfacePositions();
    await appStore.dispatch('debug.resetDemoState', {});
    showToast('已重置为初始 9 张标杆种子卡未打卡状态');
  });

  btnThemeSwitch.addEventListener('click', async () => {
    const cfg = await appStore.dispatch('settings.get', {});
    const nextTheme = cfg.theme === 'dark' ? 'light' : 'dark';
    await appStore.dispatch('settings.save', { ...cfg, theme: nextTheme });
    showToast(nextTheme === 'dark' ? '已切换为静夜暖炭主题' : '已切换为暖纸日间主题');
  });

  const renderWorkbenchState = (snap: ShellSnapshot) => {
    // Theme icon
    btnThemeSwitch.replaceChildren(
      createSvgIcon(snap.theme === 'dark' ? ICONS.sun : ICONS.moon, 'w-3.5 h-3.5')
    );

    // Minimized to tray visibility
    if (snap.minimizedToTray) {
      pillAnchor.classList.add('opacity-0', 'scale-95', 'pointer-events-none');
      trayTooltip.classList.remove('hidden');
    } else {
      pillAnchor.classList.remove('opacity-0', 'scale-95', 'pointer-events-none');
      trayTooltip.classList.add('hidden');
    }

    // Card visibility
    if (!snap.cardVisible || snap.minimizedToTray) {
      cardAnchor.classList.add('opacity-0', 'translate-y-2', 'pointer-events-none');
    } else {
      cardAnchor.classList.remove('opacity-0', 'translate-y-2', 'pointer-events-none');
    }

    menuTogglePill.textContent = snap.minimizedToTray ? '从托盘恢复桌面悬浮窗' : '收纳悬浮窗至托盘';
    menuBufferInfo.textContent = `足迹与缓冲槽（待推 ${snap.bufferedCount} 张）`;

    const stateLabel = snap.checkedInToday ? '✓ 今日已打卡' : '今日未打卡';
    hudStatusSpan.textContent = `${stateLabel} · 缓冲槽 ${snap.bufferedCount} 张 · 已沉淀 ${snap.learnedTotalCount} 张`;
  };

  desktopArea.append(pillAnchor, cardAnchor, desktopHud);
  page.append(topBar, desktopArea, settingsBackdrop, toastEl);
  root.appendChild(page);

  const unsubSnap = appStore.subscribe(renderWorkbenchState);
  const unsubTab = appStore.onOpenSettingsTab((tab) => openSettingsModal(tab));

  return () => {
    unsubSnap();
    unsubTab();
    cleanupPill();
    cleanupCard();
    cleanupSettingsInner?.();
  };
}
