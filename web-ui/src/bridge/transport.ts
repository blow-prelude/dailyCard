import type { RpcMethodMap, RpcMethodName, ServerEvent } from '@/contracts/ipc';
import { NativeWebViewTransport } from './nativeTransport';
import { MockBridgeTransport } from './mockTransport';

export type ServerEventListener = (evt: ServerEvent) => void;

export interface IBridgeTransport {
  readonly mode: 'native' | 'mock';
  invoke<M extends RpcMethodName>(
    method: M,
    params: RpcMethodMap[M]['params']
  ): Promise<RpcMethodMap[M]['result']>;
  subscribe(listener: ServerEventListener): () => void;
}

let sharedTransport: IBridgeTransport | null = null;

export function getBridgeTransport(): IBridgeTransport {
  if (!sharedTransport) {
    if (typeof window !== 'undefined' && (window.dailycard_invoke || window.chrome?.webview)) {
      sharedTransport = new NativeWebViewTransport();
    } else {
      sharedTransport = new MockBridgeTransport();
    }
  }
  return sharedTransport;
}
