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

  constructor() {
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
    if (typeof window.dailycard_invoke !== 'function') {
      throw new Error('Native WebView bridge window.dailycard_invoke is not bound');
    }

    const req: RpcRequestEnvelope<M> = {
      id: `rpc-${++this.seq}-${Date.now()}`,
      method,
      params
    };

    const rawResp = await window.dailycard_invoke(JSON.stringify(req));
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
