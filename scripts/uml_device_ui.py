"""Read a signed HarmoSail app's controls from an HDC UI layout."""
import re


def _collect(tree):
    nodes = {}
    attrs = tree.get('attributes', {})
    if attrs.get('id'):
        nodes[attrs['id']] = attrs
    label = attrs.get('text', '')
    if label in ('查看当前内存', '关闭', '显示运行统计', '隐藏运行统计',
                 '下次切出后运行 1 分钟', '下次切出后运行 3 分钟', '取消本次后台运行',
                 'Tab', '←', '↑', '↓', '→', 'Ctrl+L', 'Tab 补全', '上一条命令 ↑', '下一条命令 ↓', 'Esc', 'Ctrl+D') or label.startswith(('下次启动', '内存 · ', '来宾内存容量 ')):
        nodes[label] = attrs
    for child in tree.get('children', []):
        nodes.update(_collect(child))
    return nodes


def controls(tree):
    nodes = _collect(tree)
    # Older builds expose scrollback and the live screen separately.
    # Leave the prompt node available to tests that require one native selection.
    if 'uml-prompt' in nodes:
        history = nodes.get('uml-console', nodes['uml-prompt']).copy()
        text = nodes.get('uml-console', {}).get('text', '')
        history['text'] = (text + '\n' if text else '') + nodes['uml-prompt'].get('text', '')
        nodes['uml-console'] = history
    return nodes


def position(node):
    x1, y1, x2, y2 = map(int, re.findall(r'-?\d+', node['bounds']))
    return f'{(x1 + x2) // 2} {(y1 + y2) // 2}'


def console_delta(previous, current):
    """Append a rolling ArkUI terminal snapshot without replaying repeated log lines."""
    if current.startswith(previous):
        return current[len(previous):]
    if not current:
        return ''
    # The UI strips NULs. Across this separator the final prefix length is
    # exactly the longest suffix of the old viewport at the start of the new one.
    text = current + '\0' + previous[-len(current):]
    lengths = [0] * len(text)
    for i in range(1, len(text)):
        n = lengths[i - 1]
        while n and text[i] != text[n]:
            n = lengths[n - 1]
        lengths[i] = n + (text[i] == text[n])
    overlap = lengths[-1]
    return current[overlap:] if overlap else '\n' + current
