// SPDX-License-Identifier: GPL-2.0-only
#include "console_screen.hpp"
#include <vterm.h>
#include <algorithm>
#include <deque>
#include <utility>
#include <stdexcept>

namespace harmosail {
namespace {
constexpr size_t historyLimit = 48000;

// Scrollback callbacks supply Unicode cells, including a gap after wide characters.
void appendScalar(std::string& text, uint32_t cp) {
    if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) cp = 0xfffd;
    if (cp < 0x80) { text.push_back(static_cast<char>(cp)); return; }
    if (cp < 0x800) text.push_back(static_cast<char>(0xc0 | (cp >> 6)));
    else {
        if (cp < 0x10000) text.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        else {
            text.push_back(static_cast<char>(0xf0 | (cp >> 18)));
            text.push_back(static_cast<char>(0x80 | ((cp >> 12) & 63)));
        }
        text.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
    }
    text.push_back(static_cast<char>(0x80 | (cp & 63)));
}

using Runs = std::vector<TerminalRun>;

std::string& nextText(Runs& runs, TerminalStyle style = {}) {
    if (runs.empty() || !(runs.back().style == style)) runs.push_back({{}, style});
    return runs.back().text;
}

int rgb(VTermScreen* screen, VTermColor color) {
    if (VTERM_COLOR_IS_DEFAULT_FG(&color) || VTERM_COLOR_IS_DEFAULT_BG(&color)) return -1;
    vterm_screen_convert_color_to_rgb(screen, &color);
    return color.rgb.red << 16 | color.rgb.green << 8 | color.rgb.blue;
}

Runs renderLine(VTermScreen* screen, const VTermScreenCell* cells, int count, int row = -1) {
    Runs line;
    int padding = 0;
    bool separate = false;
    for (int i = 0; i < count; ++i) {
        const auto& cell = cells[i];
        if (cell.chars[0] == UINT32_MAX) continue;
        TerminalStyle style{rgb(screen, cell.fg), rgb(screen, cell.bg), cell.attrs.bold != 0};
        if (cell.attrs.reverse) {
            if (style.foreground < 0) style.foreground = 0xdbe8de;
            if (style.background < 0) style.background = 0x101815;
            std::swap(style.foreground, style.background);
        }
        if (!cell.chars[0] && style.background < 0) { ++padding; continue; }
        if (padding) {
            line.push_back({std::string(padding, ' '), {}, row, i - padding, padding});
            padding = 0;
        }
        const bool wide = cell.width > 1 || cell.chars[1] != 0;
        if (line.empty() || !(line.back().style == style) || (row >= 0 && (wide || separate)))
            line.push_back({{}, style, row, i});
        separate = wide;
        line.back().width += std::max<int>(1, cell.width);
        auto& text = line.back().text;
        if (!cell.chars[0]) text += ' ';
        for (auto cp : cell.chars) {
            if (!cp) break;
            appendScalar(text, cp);
        }
    }
    return line;
}

void appendRuns(Runs& to, const Runs& from) {
    for (const auto& run : from) nextText(to, run.style) += run.text;
}

}

struct ConsoleScreen::Terminal {
    int rows, cols;
    std::unique_ptr<VTerm, decltype(&vterm_free)> vt;
    VTermScreen* screen;
    std::deque<Runs> history;
    size_t historyBytes = 0;
    bool alternate = false;
    bool visible = true;
    bool mouse = false;
    std::string replies;
    VTermScreenCallbacks callbacks{};

    Terminal(int height, int width)
        : rows(height), cols(width), vt(vterm_new(rows, cols), vterm_free),
          screen(vterm_obtain_screen(vt.get())) {
        callbacks.sb_pushline = [](int count, const VTermScreenCell* cells, void* user) {
            auto& self = *static_cast<Terminal*>(user);
            Runs line = renderLine(self.screen, cells, count);
            nextText(line) += '\n';
            for (const auto& run : line) self.historyBytes += run.text.size();
            self.history.push_back(std::move(line));
            while (self.historyBytes > historyLimit) {
                for (const auto& run : self.history.front()) self.historyBytes -= run.text.size();
                self.history.pop_front();
            }
            return 1;
        };
        callbacks.sb_clear = [](void* user) {
            auto& self = *static_cast<Terminal*>(user);
            self.history.clear();
            self.historyBytes = 0;
            return 1;
        };
        callbacks.settermprop = [](VTermProp prop, VTermValue* value, void* user) {
            auto& self = *static_cast<Terminal*>(user);
            if (prop == VTERM_PROP_ALTSCREEN) self.alternate = value->boolean;
            if (prop == VTERM_PROP_CURSORVISIBLE) self.visible = value->boolean;
            if (prop == VTERM_PROP_MOUSE) self.mouse = value->number != VTERM_PROP_MOUSE_NONE;
            return 1;
        };
        vterm_set_utf8(vt.get(), 1);
        vterm_screen_enable_altscreen(screen, 1);
        vterm_screen_enable_reflow(screen, true);
        vterm_screen_set_callbacks(screen, &callbacks, this);
        vterm_output_set_callback(vt.get(), [](const char* bytes, size_t size, void* user) {
            auto& replies = static_cast<Terminal*>(user)->replies;
            if (size <= 4096 - replies.size()) replies.append(bytes, size);
        }, this);
        vterm_screen_reset(screen, 1);
        // Keep the sixteen named ANSI colors legible on the mobile dark theme.
        constexpr unsigned palette[] = {
            0x202724, 0xf07878, 0x8fd7a3, 0xe7c475, 0x84afff, 0xd398e7, 0x80d4cf, 0xdbe8de,
            0x87988e, 0xff9595, 0xabefbb, 0xffdd94, 0xa4c9ff, 0xeab4fb, 0xa2eeea, 0xf3faf6
        };
        for (int i = 0; i < 16; ++i) {
            VTermColor color;
            vterm_color_rgb(&color, palette[i] >> 16, (palette[i] >> 8) & 255, palette[i] & 255);
            vterm_state_set_palette_color(vterm_obtain_state(vt.get()), i, &color);
        }
    }
};

ConsoleScreen::ConsoleScreen(int rows, int cols) {
    if (rows < 1 || rows > 200 || cols < 1 || cols > 500)
        throw std::invalid_argument("Invalid console dimensions");
    terminal_ = std::make_unique<Terminal>(rows, cols);
}
ConsoleScreen::~ConsoleScreen() = default;

void ConsoleScreen::write(std::string_view input) {
    while (!input.empty()) {
        const auto size = std::min<size_t>(input.size(), 4096);
        vterm_input_write(terminal_->vt.get(), input.data(), size);
        input.remove_prefix(size);
    }
}

void ConsoleScreen::resize(int rows, int cols) {
    if (rows < 2 || rows > 200 || cols < 2 || cols > 500)
        throw std::invalid_argument("Invalid console dimensions");
    auto& screen = *terminal_;
    if (rows == screen.rows && cols == screen.cols) return;
    vterm_set_size(screen.vt.get(), rows, cols);
    screen.rows = rows;
    screen.cols = cols;
}

std::string ConsoleScreen::key(std::string_view name, int modifiers) {
    if (modifiers < 0 || modifiers > VTERM_ALL_MODS_MASK) return {};
    auto* vt = terminal_->vt.get();
    static constexpr std::pair<std::string_view, VTermKey> keys[] = {
        {"Enter", VTERM_KEY_ENTER}, {"Esc", VTERM_KEY_ESCAPE}, {"Backspace", VTERM_KEY_BACKSPACE},
        {"Tab", VTERM_KEY_TAB}, {"Up", VTERM_KEY_UP}, {"Down", VTERM_KEY_DOWN},
        {"Left", VTERM_KEY_LEFT}, {"Right", VTERM_KEY_RIGHT}, {"Home", VTERM_KEY_HOME},
        {"End", VTERM_KEY_END}, {"PgUp", VTERM_KEY_PAGEUP}, {"PgDn", VTERM_KEY_PAGEDOWN},
        {"Ins", VTERM_KEY_INS}, {"Del", VTERM_KEY_DEL}
    };
    auto code = VTERM_KEY_NONE;
    if (name == "PasteStart") vterm_keyboard_start_paste(vt);
    else if (name == "PasteEnd") vterm_keyboard_end_paste(vt);
    else {
        for (const auto& item : keys)
            if (item.first == name) code = item.second;
        if (name.size() >= 2 && name.front() == 'F') {
            for (int index = 1; index <= 12; ++index)
                if (name.substr(1) == std::to_string(index))
                    code = static_cast<VTermKey>(VTERM_KEY_FUNCTION_0 + index);
        }
        if (code == VTERM_KEY_NONE) return {};
        vterm_keyboard_key(vt, code, static_cast<VTermModifier>(modifiers));
    }
    return takeReplies();
}

std::string ConsoleScreen::mouse(int row, int col, int button, int modifiers) {
    auto& screen = *terminal_;
    if (!screen.mouse || row < 0 || row >= screen.rows || col < 0 || col >= screen.cols ||
        (button != 1 && button != 4 && button != 5) || modifiers < 0 || modifiers > VTERM_ALL_MODS_MASK)
        return {};
    auto* vt = screen.vt.get();
    const auto mask = static_cast<VTermModifier>(modifiers);
    vterm_mouse_move(vt, row, col, mask);
    vterm_mouse_button(vt, button, true, mask);
    if (button == 1) vterm_mouse_button(vt, button, false, mask);
    return takeReplies();
}

ConsoleFrame ConsoleScreen::frame() const {
    const auto& t = *terminal_;
    ConsoleFrame result{};
    result.rows = t.rows;
    result.cols = t.cols;
    result.alternate = t.alternate;
    result.mouse = t.mouse;
    result.cursorVisible = t.visible;
    if (!t.alternate) {
        for (const auto& line : t.history) appendRuns(result.history, line);
    }
    VTermPos cursor;
    auto* state = vterm_obtain_state(t.vt.get());
    vterm_state_get_cursorpos(state, &cursor);
    result.pendingWrap = vterm_state_get_pending_wrap(state);
    result.cursorRow = cursor.row;
    result.cursorColumn = cursor.col;
    std::vector<VTermScreenCell> cells(t.cols);
    for (int row = 0; row < t.rows; ++row) {
        for (int col = 0; col < t.cols; ++col)
            vterm_screen_get_cell(t.screen, {row, col}, &cells[col]);
        auto line = renderLine(t.screen, cells.data(), t.cols, row);
        for (auto& run : line) result.cells.push_back(std::move(run));
    }
    return result;
}

std::vector<TerminalRun> ConsoleScreen::styledSnapshot() const {
    auto view = frame();
    auto result = std::move(view.history);
    int row = 0;
    for (const auto& cell : view.cells) {
        if (cell.row > row) nextText(result).append(cell.row - row, '\n');
        nextText(result, cell.style) += cell.text;
        row = cell.row;
    }
    if (view.cursorRow > row) nextText(result).append(view.cursorRow - row, '\n');
    return result;
}

std::string ConsoleScreen::snapshot() const {
    std::string text;
    for (const auto& run : styledSnapshot()) text += run.text;
    return text;
}

std::string ConsoleScreen::takeReplies() {
    std::string result;
    result.swap(terminal_->replies);
    return result;
}
}
