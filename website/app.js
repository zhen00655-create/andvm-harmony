const copy = document.querySelector('[data-copy]');
if (copy) {
  const command = document.querySelector('pre code');
  copy.hidden = false;
  copy.addEventListener('click', async () => {
    const status = document.querySelector('[role="status"]');
    try {
      await navigator.clipboard.writeText(command.textContent);
      status.textContent = copy.dataset.success;
    } catch {
      const range = document.createRange();
      range.selectNodeContents(command);
      const selection = window.getSelection();
      selection.removeAllRanges();
      selection.addRange(range);
      status.textContent = copy.dataset.fallback;
    }
  });
}
