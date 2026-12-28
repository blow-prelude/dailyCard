import type { ShellSnapshot } from '@/contracts/ipc';
import { appStore } from '@/store/appStore';
import { createSvgIcon, ICONS } from '@/utils/dom';
import { createPillDrag } from './pillDrag';

export interface PillMountOptions {
  onDragDelta?: (dx: number, dy: number) => void;
  onOpenSettingsRequested?: () => void;
}

export function mountPillWidget(
  container: HTMLElement,
  options: PillMountOptions = {}
): () => void {
  container.replaceChildren();

  const wrapper = document.createElement('div');
  wrapper.className = 'inline-flex items-center group';

  const pillBox = document.createElement('div');
  pillBox.className =
    'dc-ease dc-pill-shadow flex items-center rounded-full border border-line bg-paper px-1 py-1 select-none touch-none cursor-grab active:cursor-grabbing';

  const mainArea = document.createElement('div');
  mainArea.className = 'flex items-center gap-2 pl-2.5 pr-1.5 py-0.5 text-xs font-medium text-ink';

  const statusDot = document.createElement('span');
  statusDot.className = 'w-2 h-2 rounded-full bg-amberdot dc-dot-breathe shrink-0';

  const labelEl = document.createElement('span');
  labelEl.className = 'whitespace-nowrap tracking-wide';
  labelEl.textContent = '今日待拾';

  mainArea.append(statusDot, labelEl);

  const btnMinimize = document.createElement('button');
  btnMinimize.type = 'button';
  btnMinimize.title = '最小化收纳至系统托盘';
  btnMinimize.className =
    'dc-ease ml-0.5 w-5 h-5 rounded-full flex items-center justify-center text-ink-muted opacity-55 group-hover:opacity-100 hover:bg-paper-subtle hover:text-ink';
  btnMinimize.appendChild(createSvgIcon(ICONS.minus, 'w-3 h-3'));

  btnMinimize.addEventListener('pointerdown', (e) => {
    e.stopPropagation();
  });
  btnMinimize.addEventListener('click', (e) => {
    e.stopPropagation();
    void appStore.dispatch('shell.minimizeToTray', {});
  });

  pillBox.append(mainArea, btnMinimize);
  wrapper.appendChild(pillBox);
  container.appendChild(wrapper);

  let gesture: { id: number; track: ReturnType<typeof createPillDrag> } | undefined;
  const moveBy = options.onDragDelta ?? ((dx: number, dy: number) => {
    void appStore.dispatch('shell.movePillBy', { dx, dy });
  });
  const capture = async (x: number, y: number) => {
    try {
      const result = await appStore.dispatch('shell.beginPillDrag', { x, y });
      return result.captured;
    } catch (error) {
      console.warn('[DailyCard] Native mouse capture unavailable, continuing in WebView', error);
      return false;
    }
  };

  pillBox.addEventListener('pointerdown', (e: PointerEvent) => {
    if (e.button !== 0 || !e.isPrimary) return;
    const nativeMouse = !options.onDragDelta && e.pointerType === 'mouse';
    gesture = { id: e.pointerId, track: createPillDrag(e, moveBy, nativeMouse ? capture : undefined) };
    pillBox.setPointerCapture(e.pointerId);
  });

  pillBox.addEventListener('pointermove', (e: PointerEvent) => {
    if (gesture?.id === e.pointerId) gesture.track(e.screenX, e.screenY);
  });

  const finishPointer = (e: PointerEvent) => {
    if (gesture?.id !== e.pointerId) return;
    const dragged = gesture.track(e.screenX, e.screenY, true);
    gesture = undefined;
    if (!dragged) {
      const snap = appStore.currentSnapshot;
      if (snap?.pillState === 'unconfigured') {
        if (options.onOpenSettingsRequested) {
          options.onOpenSettingsRequested();
        } else {
          void appStore.dispatch('shell.openSettings', { tab: 'config' });
        }
      } else {
        void appStore.dispatch('shell.toggleCard', {});
      }
    }
  };

  pillBox.addEventListener('pointerup', finishPointer);
  const cancelPointer = (e: PointerEvent) => {
    if (gesture?.id === e.pointerId) gesture = undefined;
  };
  pillBox.addEventListener('pointercancel', cancelPointer);
  pillBox.addEventListener('lostpointercapture', cancelPointer);
  pillBox.addEventListener('contextmenu', (e) => {
    e.preventDefault();
    if (options.onOpenSettingsRequested) {
      options.onOpenSettingsRequested();
    } else {
      void appStore.dispatch('shell.openSettings', { tab: 'config' });
    }
  });

  const renderSnapshot = (snap: ShellSnapshot) => {
    pillBox.classList.toggle(
      'dc-pill-dimmed',
      snap.pillState === 'checked_in' && !(snap.isReplenishing && snap.bufferedCount === 0)
    );

    if (snap.isReplenishing && snap.bufferedCount === 0) {
      statusDot.className = 'w-2 h-2 rounded-full bg-amberdot dc-dot-breathe shrink-0';
      labelEl.textContent = '⟳ 正在抓取…';
      return;
    }

    switch (snap.pillState) {
      case 'checked_in':
        statusDot.className = 'w-2 h-2 rounded-full bg-sagedot shrink-0';
        labelEl.textContent = '✓ 今日已打卡';
        break;
      case 'unconfigured':
        statusDot.className = 'w-2 h-2 rounded-full bg-amberdot shrink-0';
        labelEl.textContent = '⚙ 待配置接口';
        break;
      case 'sync_error':
        statusDot.className = 'w-2 h-2 rounded-full bg-danger shrink-0';
        labelEl.textContent = '⟳ 待同步';
        break;
      case 'unchecked':
      default:
        statusDot.className = 'w-2 h-2 rounded-full bg-amberdot dc-dot-breathe shrink-0';
        labelEl.textContent = '今日待拾';
        break;
    }
  };

  const unsubscribe = appStore.subscribe(renderSnapshot);
  return () => {
    unsubscribe();
  };
}

export function mountPillSurfacePage(root: HTMLElement): () => void {
  document.body.classList.add('surface-transparent');
  root.replaceChildren();
  const gutter = document.createElement('div');
  gutter.className = 'w-full h-full p-2 flex items-center justify-end';
  root.appendChild(gutter);
  const cleanup = mountPillWidget(gutter);
  return () => {
    cleanup();
    document.body.classList.remove('surface-transparent');
  };
}
