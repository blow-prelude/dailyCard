import type {
  RpcMethodMap,
  RpcMethodName,
  RpcRequestEnvelope,
  RpcResponseEnvelope,
  ServerEvent
} from '@/contracts/ipc';
import type { IBridgeTransport, ServerEventListener } from './transport';

export class NativeWebViewTransport implements IBridgeTransport {
  public readonly mode = 'native' as const;
  private seq = 0;
  private listeners = new Set<ServerEventListener>();
  private pending = new Map<string, (response: unknown) => void>();

  constructor() {
    window.chrome?.webview?.addEventListener('message', ({ data }) => {
      if (data?.event) {
        window.__dailycard_on_event?.(data);
      } else if (typeof data?.id === 'string') {
        const complete = this.pending.get(data.id);
        this.pending.delete(data.id);
        complete?.(data);
      }
    });
    window.__dailycard_on_event = (rawPayload: string | unknown) => {
      try {
        const parsed: ServerEvent =
          typeof rawPayload === 'string' ? JSON.parse(rawPayload) : (rawPayload as ServerEvent);
        for (const listener of this.listeners) {
          listener(parsed);
        }
      } catch (err) {
        console.error('[DailyCard] Failed to parse host event:', err);
      }
    };
  }

  public async invoke<M extends RpcMethodName>(
    method: M,
    params: RpcMethodMap[M]['params']
  ): Promise<RpcMethodMap[M]['result']> {
    const req: RpcRequestEnvelope<M> = {
      id: `rpc-${++this.seq}-${Date.now()}`,
      method,
      params
    };

    const payload = JSON.stringify(req);
    const webview = window.chrome?.webview;
    const rawResp = webview
      ? await new Promise<unknown>((resolve, reject) => {
          this.pending.set(req.id, resolve);
          try {
            webview.postMessage(payload);
          } catch (err) {
            this.pending.delete(req.id);
            reject(err);
          }
        })
      : await window.dailycard_invoke!(payload);
    const resp: RpcResponseEnvelope<RpcMethodMap[M]['result']> =
      typeof rawResp === 'string' ? JSON.parse(rawResp) : (rawResp as RpcResponseEnvelope<RpcMethodMap[M]['result']>);

    if (!resp.ok) {
      throw new Error(resp.error?.message || `RPC error calling ${method}`);
    }

    return resp.data as RpcMethodMap[M]['result'];
  }

  public subscribe(listener: ServerEventListener): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }
}
