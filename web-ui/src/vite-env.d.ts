/// <reference types="vite/client" />

declare interface Window {
  dailycard_invoke?: (requestJson: string) => Promise<string | unknown>;
  __dailycard_on_event?: (eventPayload: string | unknown) => void;
}
