// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace harmosail {
struct TerminalStyle {
    int foreground = -1;
    int background = -1;
    bool bold = false;
    bool operator==(const TerminalStyle& other) const {
        return foreground == other.foreground && background == other.background && bold == other.bold;
    }
};

struct TerminalRun {
    std::string text;
    TerminalStyle style;
    int row = -1;
    int column = 0;
    int width = 0;
};

struct ConsoleFrame {
    std::vector<TerminalRun> history;
    std::vector<TerminalRun> cells;
    int rows, cols;
    int cursorRow, cursorColumn;
    bool cursorVisible, pendingWrap, alternate, mouse;
};

class ConsoleScreen {
public:
    ConsoleScreen(int rows = 30, int cols = 160);
    ~ConsoleScreen();
    void write(std::string_view input);
    void resize(int rows, int cols);
    ConsoleFrame frame() const;
    std::string key(std::string_view name, int modifiers);
    std::string mouse(int row, int col, int button, int modifiers);
    std::vector<TerminalRun> styledSnapshot() const;
    std::string snapshot() const;
    std::string takeReplies();
private:
    struct Terminal;
    std::unique_ptr<Terminal> terminal_;
};
}
