import type { ShellSnapshot } from '@/contracts/ipc';
import { appStore } from '@/store/appStore';
import { createSvgIcon, ICONS } from '@/utils/dom';
import { renderSafeCardBody } from '@/utils/safeText';

export interface CardMountOptions {
  onOpenSettingsRequested?: () => void;
  onCardActionFeedback?: (message: string) => void;
}

export function mountCardWidget(
  container: HTMLElement,
  options: CardMountOptions = {}
): () => void {
  container.replaceChildren();

  const cardShell = document.createElement('div');
  cardShell.className =
    'dc-ease dc-card-shadow w-full max-w-[436px] rounded-card border border-line bg-paper p-5 flex flex-col justify-between text-ink';

  // 1. Top Meta Header
  const headerBar = document.createElement('div');
  headerBar.className = 'flex items-center justify-between gap-2 mb-3';

  const leftBadges = document.createElement('div');
  leftBadges.className = 'flex items-center gap-1.5 min-w-0';

  const domainBadge = document.createElement('span');
  domainBadge.className =
    'px-2.5 py-0.5 rounded-md bg-paper-subtle text-ink text-xs font-medium truncate';

  const stepBadge = document.createElement('span');
  stepBadge.className =
    'px-2 py-0.5 rounded-md border border-line text-ink-muted text-xs shrink-0';

  leftBadges.append(domainBadge, stepBadge);

  const rightMeta = document.createElement('div');
  rightMeta.className = 'flex items-center gap-2 shrink-0 text-xs text-ink-muted';

  const replenishTag = document.createElement('span');
  replenishTag.className = 'hidden items-center gap-1 text-amberdot';
  replenishTag.title = '后台正在静默检索补充 3×3 知识点';
  const replenishDot = document.createElement('span');
  replenishDot.className = 'w-1.5 h-1.5 rounded-full bg-amberdot dc-dot-breathe';
  const replenishLabel = document.createElement('span');
  replenishLabel.textContent = '补货中';
  replenishTag.append(replenishDot, replenishLabel);

  const charCountEl = document.createElement('span');
  charCountEl.className = 'font-mono tabular-nums';

  const btnOpenSettings = document.createElement('button');
  btnOpenSettings.type = 'button';
  btnOpenSettings.title = '打开设置与学习足迹';
  btnOpenSettings.className =
    'dc-ease w-6 h-6 rounded-md flex items-center justify-center text-ink-muted hover:bg-paper-subtle hover:text-ink';
  btnOpenSettings.appendChild(createSvgIcon(ICONS.sliders, 'w-3.5 h-3.5'));
  btnOpenSettings.addEventListener('click', () => {
    if (options.onOpenSettingsRequested) {
      options.onOpenSettingsRequested();
    } else {
      void appStore.dispatch('shell.openSettings', { tab: 'config' });
    }
  });

  const btnClose = document.createElement('button');
  btnClose.type = 'button';
  btnClose.title = '收起卡片（不改变当前卡片已学状态）';
  btnClose.className =
    'dc-ease w-6 h-6 rounded-md flex items-center justify-center text-ink-muted hover:bg-paper-subtle hover:text-ink';
  btnClose.appendChild(createSvgIcon(ICONS.close, 'w-3.5 h-3.5'));
  btnClose.addEventListener('click', () => {
    void appStore.dispatch('shell.hideCard', {});
  });

  rightMeta.append(replenishTag, charCountEl, btnOpenSettings, btnClose);
  headerBar.append(leftBadges, rightMeta);

  // 2. Main Content Body
  const contentArea = document.createElement('div');
  contentArea.className = 'dc-card-content min-h-[154px] flex flex-col justify-center';

  const articleBox = document.createElement('div');
  const titleEl = document.createElement('h2');
  titleEl.className = 'text-[15px] font-semibold leading-[1.48] text-ink mb-2.5 select-text';

  const bodyEl = document.createElement('p');
  bodyEl.className = 'text-[13.5px] leading-[1.78] text-ink opacity-90 select-text';

  articleBox.append(titleEl, bodyEl);

  // Empty state box when buffer is exhausted
  const emptyBox = document.createElement('div');
  emptyBox.className = 'hidden py-6 text-center space-y-3';
  const emptyTitle = document.createElement('p');
  emptyTitle.className = 'text-xs text-ink-muted';
  emptyTitle.textContent = '当前缓冲槽暂无待推送卡片，请配置接口或立即拉取新一批知识点。';
  const emptyBtnRow = document.createElement('div');
  emptyBtnRow.className = 'flex items-center justify-center gap-2';

  const btnGoConfig = document.createElement('button');
  btnGoConfig.type = 'button';
  btnGoConfig.className =
    'dc-ease px-3 py-1.5 rounded-lg border border-line-strong bg-paper-elevated hover:border-accent text-xs text-ink';
  btnGoConfig.textContent = '接口设置';
  btnGoConfig.addEventListener('click', () => {
    if (options.onOpenSettingsRequested) {
      options.onOpenSettingsRequested();
    } else {
      void appStore.dispatch('shell.openSettings', { tab: 'config' });
    }
  });

  const btnFetchNow = document.createElement('button');
  btnFetchNow.type = 'button';
  btnFetchNow.className =
    'dc-ease px-3 py-1.5 rounded-lg bg-accent hover:bg-accent-hover text-accent-fg text-xs font-medium disabled:opacity-55 disabled:cursor-not-allowed';
  btnFetchNow.textContent = '立即抓取 3×3';
  btnFetchNow.addEventListener('click', () => {
    if (btnFetchNow.disabled) return;
    void appStore.dispatch('buffer.triggerReplenish', {});
  });

  const emptyErrorHint = document.createElement('p');
  emptyErrorHint.className = 'hidden text-xs text-danger px-2 leading-relaxed';

  emptyBtnRow.append(btnGoConfig, btnFetchNow);
  emptyBox.append(emptyTitle, emptyErrorHint, emptyBtnRow);

  contentArea.append(articleBox, emptyBox);

  // 3. Bottom Action Bar (Strictly 3 buttons: 已学过 / 再来一个 / 打卡)
  const footerBar = document.createElement('div');
  footerBar.className =
    'pt-3.5 mt-4 border-t border-line flex items-center justify-between gap-2';

  const statusHint = document.createElement('div');
  statusHint.className = 'text-xs text-ink-muted flex items-center gap-1.5 truncate';

  const actionGroup = document.createElement('div');
  actionGroup.className = 'flex items-center gap-1.5 shrink-0';

  const btnKnown = document.createElement('button');
  btnKnown.type = 'button';
  btnKnown.title = '仅将当前单张标记已掌握并切换下一张（不触发打卡）';
  btnKnown.className =
    'dc-ease px-2.5 py-1.5 rounded-lg text-xs text-ink-muted hover:text-ink hover:bg-paper-subtle disabled:opacity-40';
  btnKnown.textContent = '已学过';

  const btnAnother = document.createElement('button');
  btnAnother.type = 'button';
  btnAnother.title = '完成今日打卡并立即切换下一张知识卡';
  btnAnother.className =
    'dc-ease px-3 py-1.5 rounded-lg border border-line-strong bg-paper-elevated hover:border-accent text-xs font-medium text-ink disabled:opacity-40';
  btnAnother.textContent = '再来一个';

  const btnCheckIn = document.createElement('button');
  btnCheckIn.type = 'button';
  btnCheckIn.className =
    'dc-ease px-4 py-1.5 rounded-lg bg-accent hover:bg-accent-hover text-accent-fg text-xs font-medium disabled:opacity-40';
  btnCheckIn.textContent = '打卡';

  actionGroup.append(btnKnown, btnAnother, btnCheckIn);
  footerBar.append(statusHint, actionGroup);

  cardShell.append(headerBar, contentArea, footerBar);
  container.appendChild(cardShell);

  let renderedCardId: string | null = null;
  let busy = false;

  const triggerCardSwapAnim = () => {
    articleBox.classList.remove('dc-card-enter');
    // Force reflow so animation replays cleanly
    void articleBox.offsetWidth;
    articleBox.classList.add('dc-card-enter');
  };

  btnKnown.addEventListener('click', async () => {
    const snap = appStore.currentSnapshot;
    if (busy || !snap?.currentCard) return;
    busy = true;
    try {
      const wasChecked = snap.checkedInToday;
      await appStore.dispatch('card.markKnown', { cardId: snap.currentCard.id });
      options.onCardActionFeedback?.(
        wasChecked ? '已记入掌握库，已切换下一张' : '已标记学过（未触发打卡），已切换下一张'
      );
    } finally {
      busy = false;
    }
  });

  btnAnother.addEventListener('click', async () => {
    const snap = appStore.currentSnapshot;
    if (busy || !snap?.currentCard) return;
    busy = true;
    try {
      const wasChecked = snap.checkedInToday;
      await appStore.dispatch('card.nextWithCheckIn', { cardId: snap.currentCard.id });
      options.onCardActionFeedback?.(
        wasChecked ? '已记录加餐学习，继续下一张' : '✓ 今日打卡完成！已为你展开下一张递进卡'
      );
    } finally {
      busy = false;
    }
  });

  btnCheckIn.addEventListener('click', async () => {
    const snap = appStore.currentSnapshot;
    if (busy || !snap?.currentCard) return;
    busy = true;
    const cardId = snap.currentCard.id;
    const prevLabel = btnCheckIn.textContent;
    btnCheckIn.textContent = '✓ 已打卡';
    setTimeout(async () => {
      try {
        await appStore.dispatch('card.checkInAndClose', { cardId });
        options.onCardActionFeedback?.('✓ 今日打卡完成，卡片已自动收起');
      } finally {
        btnCheckIn.textContent = prevLabel;
        busy = false;
      }
    }, 220);
  });

  const renderSnapshot = (snap: ShellSnapshot) => {
    if (snap.isReplenishing) {
      replenishTag.classList.remove('hidden');
      replenishTag.classList.add('inline-flex');
      replenishLabel.textContent = snap.replenishStage ? '抓取中' : '补货中';
      replenishTag.title = snap.replenishStage || '后台正在静默检索补充 3×3 知识点';
    } else {
      replenishTag.classList.add('hidden');
      replenishTag.classList.remove('inline-flex');
    }

    // Footer check-in status hint & primary button text
    statusHint.replaceChildren();
    if (snap.checkedInToday) {
      const okSpan = document.createElement('span');
      okSpan.className = 'text-sagedot font-medium';
      okSpan.textContent = '✓ 今日已打卡';
      const subSpan = document.createElement('span');
      subSpan.textContent = '· 加餐阅读';
      statusHint.append(okSpan, subSpan);
      btnCheckIn.textContent = '阅毕收起';
    } else {
      statusHint.textContent = `今日待打卡 · 累计 ${snap.streakDays} 天`;
      btnCheckIn.textContent = '打卡';
    }

    const card = snap.currentCard;
    if (!card) {
      renderedCardId = null;
      articleBox.classList.add('hidden');
      emptyBox.classList.remove('hidden');
      domainBadge.textContent = snap.isReplenishing ? '正在抓取新卡片' : '缓冲槽空载';
      stepBadge.textContent = '--';
      charCountEl.textContent = '0 字';
      btnKnown.disabled = true;
      btnAnother.disabled = true;
      btnCheckIn.disabled = true;

      if (snap.isReplenishing) {
        emptyTitle.className = 'text-xs font-medium text-amberdot';
        emptyTitle.textContent =
          snap.replenishStage || '正在联网检索权威技术文档并合成 3×3 递进卡片（约 20~30 秒）…';
        emptyErrorHint.classList.add('hidden');
        btnFetchNow.disabled = true;
        btnFetchNow.textContent = '抓取合成中…';
      } else {
        emptyTitle.className = 'text-xs text-ink-muted';
        emptyTitle.textContent = '当前缓冲槽暂无待推送卡片，请配置接口或立即拉取新一批知识点。';
        btnFetchNow.disabled = false;
        btnFetchNow.textContent = snap.lastSyncError ? '重新抓取 3×3' : '立即抓取 3×3';
        if (snap.lastSyncError) {
          emptyErrorHint.textContent = `上次抓取未完成：${snap.lastSyncError}`;
          emptyErrorHint.classList.remove('hidden');
        } else {
          emptyErrorHint.classList.add('hidden');
        }
      }
      return;
    }

    articleBox.classList.remove('hidden');
    emptyBox.classList.add('hidden');
    btnKnown.disabled = false;
    btnAnother.disabled = false;
    btnCheckIn.disabled = false;

    // Avoid flashing the next card's text mid-collapse when cardVisible turns false
    if (!snap.cardVisible && renderedCardId !== null) {
      return;
    }

    domainBadge.textContent = card.domain;
    stepBadge.textContent = `递进 ${card.stepIndex}/${card.stepTotal}`;
    charCountEl.textContent = `${card.charCount} 字`;

    if (renderedCardId !== card.id) {
      renderedCardId = card.id;
      contentArea.scrollTop = 0;
      titleEl.textContent = card.title;
      renderSafeCardBody(bodyEl, card.body);
      triggerCardSwapAnim();
    }
  };

  const unsubscribe = appStore.subscribe(renderSnapshot);
  return () => {
    unsubscribe();
  };
}

export function mountCardSurfacePage(root: HTMLElement): () => void {
  document.body.classList.add('surface-transparent');
  root.replaceChildren();

  const gutter = document.createElement('div');
  gutter.className = 'w-full p-3.5 flex justify-end';
  root.appendChild(gutter);

  const cleanupWidget = mountCardWidget(gutter);

  const onKeyDown = (e: KeyboardEvent) => {
    if (e.key === 'Escape') {
      void appStore.dispatch('shell.hideCard', {});
    }
  };
  window.addEventListener('keydown', onKeyDown);

  return () => {
    window.removeEventListener('keydown', onKeyDown);
    cleanupWidget();
    document.body.classList.remove('surface-transparent');
  };
}
