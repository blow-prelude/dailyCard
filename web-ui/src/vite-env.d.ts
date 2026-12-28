/// <reference types="vite/client" />

declare interface Window {
  chrome?: {
    webview?: {
      postMessage(message: string): void;
      addEventListener(type: 'message', listener: (e: MessageEvent) => void): void;
    };
  };
  dailycard_invoke?: (requestJson: string) => Promise<string | unknown>;
  __dailycard_on_event?: (eventPayload: string | unknown) => void;
}
