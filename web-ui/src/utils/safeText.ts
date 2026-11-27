/**
 * Safely renders concise knowledge card body text containing inline `code` and **bold**
 * using pure DOM node construction (zero innerHTML / XSS-free).
 */
export function renderSafeCardBody(container: HTMLElement, text: string): void {
  container.replaceChildren();
  // Match either `code` or **bold**
  const tokenRegex = /(`[^`]+`|\*\*[^*]+\*\*)/g;
  let lastIdx = 0;
  let match: RegExpExecArray | null;

  while ((match = tokenRegex.exec(text)) !== null) {
    if (match.index > lastIdx) {
      container.appendChild(document.createTextNode(text.slice(lastIdx, match.index)));
    }
    const token = match[0];
    if (token.startsWith('`') && token.endsWith('`')) {
      const codeEl = document.createElement('code');
      codeEl.className = 'dc-code';
      codeEl.textContent = token.slice(1, -1);
      container.appendChild(codeEl);
    } else if (token.startsWith('**') && token.endsWith('**')) {
      const strongEl = document.createElement('strong');
      strongEl.className = 'font-semibold text-ink';
      strongEl.textContent = token.slice(2, -2);
      container.appendChild(strongEl);
    } else {
      container.appendChild(document.createTextNode(token));
    }
    lastIdx = tokenRegex.lastIndex;
  }

  if (lastIdx < text.length) {
    container.appendChild(document.createTextNode(text.slice(lastIdx)));
  }
}

export function formatConsumedTime(iso: string): string {
  try {
    const d = new Date(iso);
    const mm = String(d.getMonth() + 1).padStart(2, '0');
    const dd = String(d.getDate()).padStart(2, '0');
    const hh = String(d.getHours()).padStart(2, '0');
    const min = String(d.getMinutes()).padStart(2, '0');
    return `${mm}-${dd} ${hh}:${min}`;
  } catch {
    return iso;
  }
}
