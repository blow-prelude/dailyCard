import '@/styles/theme.css';
import type { SettingsTabId } from '@/contracts/ipc';
import { appStore } from '@/store/appStore';
import { mountPillSurfacePage } from '@/views/pillView';
import { mountCardSurfacePage } from '@/views/cardView';
import { mountSettingsSurfacePage } from '@/views/settingsView';
import { mountWorkbenchPage } from '@/views/workbenchView';

let activeCleanup: (() => void) | null = null;

function parseRoute(): { surface: 'pill' | 'card' | 'settings' | 'workbench'; tab?: SettingsTabId } {
  const rawHash = window.location.hash || '';
  const [pathPart, queryPart] = rawHash.replace(/^#/, '').split('?');
  const params = new URLSearchParams(queryPart || '');
  const tabParam = params.get('tab') as SettingsTabId | null;

  switch (pathPart) {
    case '/pill':
      return { surface: 'pill' };
    case '/card':
      return { surface: 'card' };
    case '/settings':
      return { surface: 'settings', tab: tabParam ?? undefined };
    case '/workbench':
    default:
      return { surface: 'workbench' };
  }
}

function mountCurrentRoute(): void {
  const root = document.getElementById('app');
  if (!root) return;

  activeCleanup?.();
  const route = parseRoute();

  switch (route.surface) {
    case 'pill':
      activeCleanup = mountPillSurfacePage(root);
      break;
    case 'card':
      activeCleanup = mountCardSurfacePage(root);
      break;
    case 'settings':
      activeCleanup = mountSettingsSurfacePage(root, route.tab);
      break;
    case 'workbench':
    default:
      activeCleanup = mountWorkbenchPage(root);
      break;
  }
}

async function bootstrap(): Promise<void> {
  await appStore.initialize();
  mountCurrentRoute();
  window.addEventListener('hashchange', mountCurrentRoute);
}

void bootstrap();
