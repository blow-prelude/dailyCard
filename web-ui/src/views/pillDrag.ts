// One tracker per press. Once the host captures the mouse it owns all movement,
// including any pointer events still queued in WebView2.
export function createPillDrag(
  press: Pick<PointerEvent, 'screenX' | 'screenY' | 'clientX' | 'clientY'>,
  moveBy: (dx: number, dy: number) => void,
  capture?: (x: number, y: number) => Promise<boolean>
) {
  let owner: 'click' | 'pending' | 'host' | 'view' = 'click';
  let totalX = 0;
  let totalY = 0;
  let sentX = 0;
  let sentY = 0;

  const flush = () => {
    const dx = totalX - sentX;
    const dy = totalY - sentY;
    sentX = totalX;
    sentY = totalY;
    if (dx || dy) moveBy(dx, dy);
  };

  return (screenX: number, screenY: number, released = false): boolean => {
    const x = screenX - press.screenX;
    const y = screenY - press.screenY;
    if (owner === 'click' && Math.hypot(x, y) < 4) return false;
    // Round cumulative travel so fractional CSS pixels survive slow drags.
    totalX = Math.round(x);
    totalY = Math.round(y);
    if (owner === 'click') {
      if (capture && !released) {
        owner = 'pending';
        void capture(Math.round(press.clientX), Math.round(press.clientY)).then((captured) => {
          owner = captured ? 'host' : 'view';
          if (!captured) flush();
        });
      } else {
        owner = 'view';
      }
    }
    if (owner === 'view') flush();
    return true;
  };
}
