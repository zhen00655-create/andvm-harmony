// SPDX-License-Identifier: GPL-2.0-only
#include "console_screen.hpp"
#include <algorithm>
#include <cassert>
#include <stdexcept>

int main() {
    harmosail::ConsoleScreen boundary(16, 43);
    boundary.write(std::string(42, 'p'));
    assert(!boundary.frame().pendingWrap && boundary.frame().cursorColumn == 42);
    boundary.write(" ");
    assert(boundary.frame().pendingWrap && boundary.frame().cursorColumn == 42);
    boundary.write("z");
    assert(!boundary.frame().pendingWrap && boundary.frame().cursorRow == 1 && boundary.frame().cursorColumn == 1);
    boundary.write("\r\n" + std::string(43, 'a') + "\r");
    assert(!boundary.frame().pendingWrap && boundary.frame().cursorColumn == 0);

    harmosail::ConsoleScreen shrinking(20, 74);
    const std::string longLine = std::string(650, 'x') + "newest";
    shrinking.write(longLine);
    shrinking.resize(7, 37);
    auto shrunk = shrinking.frame();
    assert(shrunk.cursorRow == 6 && shrunk.cursorColumn == 656 % 37);
    assert(shrunk.cells.back().text.find("newest") != std::string::npos);
    auto joined = shrinking.snapshot();
    joined.erase(std::remove(joined.begin(), joined.end(), '\n'), joined.end());
    assert(joined == longLine);

    harmosail::ConsoleScreen wide(15, 75);
    const auto mixed = std::string(42, 'a') + "中B门> ";
    wide.write(mixed);
    for (int round = 0; round < 3; ++round) {
        wide.resize(12, 43);
        const auto narrow = wide.frame();
        assert(narrow.cells[1].text == "中" && narrow.cells[1].row == 1 &&
               narrow.cells[1].column == 0 && narrow.cells[1].width == 2);
        assert(narrow.cursorRow == 1 && narrow.cursorColumn == 7);
        wide.resize(16, 75);
        assert(wide.snapshot() == mixed && wide.frame().cursorColumn == 49);
    }
    wide.resize(12, 49);
    assert(wide.frame().pendingWrap && wide.frame().cursorColumn == 48);
    wide.resize(17, 49);
    assert(wide.frame().pendingWrap && wide.frame().cursorColumn == 48);
    wide.write("a");
    assert(wide.snapshot() == mixed + "\na" && wide.frame().cursorColumn == 1);

    harmosail::ConsoleScreen pair(8, 44);
    pair.write(std::string(42, 'a') + "中");
    pair.resize(10, 70);
    assert(!pair.frame().pendingWrap && pair.frame().cursorColumn == 44);
    pair.write("x");
    assert(pair.snapshot() == std::string(42, 'a') + "中x");

    harmosail::ConsoleScreen mobile(22, 44);
    mobile.write("(base) \x1b[32mstudent@long-linux-hostname-123\x1b[0m:~$ ");
    auto prompt = mobile.frame();
    assert(prompt.cursorRow == 0 && prompt.cursorColumn == 42 && prompt.cursorVisible);
    assert(!prompt.alternate && !prompt.mouse && prompt.cols == 44 && prompt.rows == 22);
    mobile.write("abcd");
    assert(mobile.frame().cursorRow == 1 && mobile.frame().cursorColumn == 2);
    mobile.resize(34, 80);
    assert(mobile.frame().cols == 80 && mobile.frame().rows == 34);
    assert(mobile.snapshot().find("abcd") != std::string::npos);
    mobile.write("\x1b[?1049h\x1b[H\x1b[?25l\x1b[?1000h\x1b[?1006h");
    mobile.write("中文A\x1b[5;8Hcursor\x1b[3;4H");
    auto editor = mobile.frame();
    assert(editor.alternate && editor.mouse && !editor.cursorVisible && editor.history.empty());
    assert(editor.cursorRow == 2 && editor.cursorColumn == 3);
    assert(editor.cells.front().column == 0 && editor.cells.back().row == 4);
    assert(mobile.mouse(3, 5, 1, 0) == "\x1b[<0;6;4M\x1b[<0;6;4m");
    assert(mobile.mouse(3, 5, 4, 0) == "\x1b[<64;6;4M");
    assert(mobile.mouse(3, 5, 5, 0) == "\x1b[<65;6;4M");
    assert(mobile.mouse(34, 5, 1, 0).empty() && mobile.mouse(1, -1, 1, 0).empty());
    mobile.write("\x1b[?25h\x1b[?1000l\x1b[?1006l\x1b[?1049l");
    assert(mobile.frame().cursorVisible && !mobile.frame().mouse && !mobile.frame().alternate);
    assert(mobile.mouse(0, 0, 1, 0).empty());
    assert(mobile.key("Up", 0) == "\x1b[A" && mobile.key("Up", 1) == "\x1b[1;2A");
    mobile.write("\x1b[?1h");
    assert(mobile.key("Up", 0) == "\x1bOA");
    assert(mobile.key("Tab", 1) == "\x1b[Z" && mobile.key("F12", 0) == "\x1b[24~");
    assert(mobile.key("Enter", 0) == "\r" && mobile.key("Esc", 0) == "\x1b");
    assert(mobile.key("PasteStart", 0).empty());
    mobile.write("\x1b[?2004h");
    assert(mobile.key("PasteStart", 0) == "\x1b[200~" && mobile.key("PasteEnd", 0) == "\x1b[201~");
    try {
        mobile.resize(0, 400);
        assert(false);
    } catch (const std::invalid_argument&) {}
    assert(mobile.frame().rows == 34);
    harmosail::ConsoleScreen background(32, 72);
    background.write("\x1b[30;1Hwork$ \x1b[?1049h\x1b[Heditor-only");
    background.resize(12, 42);
    background.write("\x1b[?1049l");
    assert(background.snapshot().find("editor-only") == std::string::npos);
    assert(background.snapshot().find("work$ ") != std::string::npos);
    assert(background.frame().cursorRow < 12 && background.frame().cursorColumn == 6);
    harmosail::ConsoleScreen rotated(15, 44);
    for (int cycle = 0; cycle < 12; ++cycle) {
        rotated.write(std::string(1100, 'a') + "\r\n中文提示> ");
        rotated.resize(32, 79);
        rotated.write("\x1b[?1049h\x1b[H");
        rotated.resize(15, 44);
        rotated.write("\x1b[?1049l");
        auto frame = rotated.frame();
        assert(frame.cursorRow >= 0 && frame.cursorRow < frame.rows);
        assert(frame.cursorColumn >= 0 && frame.cursorColumn < frame.cols);
        assert(!frame.history.empty());
    }

    harmosail::ConsoleScreen screen(3, 20);
    screen.write("loading 100 bytes\r5%\x1b[");
    screen.write("K\r100%\r\n$ ");
    assert(screen.snapshot() == "100%\n$ ");
    screen.write("ax\bZ\x1b[6");
    screen.write("n");
    assert(screen.snapshot() == "100%\n$ aZ");
    assert(screen.takeReplies() == "\x1b[2;5R");
    screen.write("\r\n\xe4\xb8");
    screen.write("\xad文\x1b[6n");
    assert(screen.takeReplies() == "\x1b[3;5R");
    screen.write("\r\nend");
    assert(screen.snapshot() == "100%\n$ aZ\n中文\nend");
    screen.write("\x1b[?1049h\x1b[Htop");
    assert(screen.snapshot() == "top");
    screen.write("\x1b[?1049l");
    assert(screen.snapshot() == "100%\n$ aZ\n中文\nend");
    screen.write("\r\na\r\nb\r\nc");
    assert(screen.snapshot().find("中文\nend") != std::string::npos);
    screen.write("\x1b[3J\x1b[2J\x1b[H$ ");
    assert(screen.snapshot() == "$ ");
    screen.write("\x1b]52;c;bmV2ZXI=\a");
    assert(screen.takeReplies().empty() && screen.snapshot() == "$ ");
    harmosail::ConsoleScreen color(2, 16);
    color.write("x\x1b[1;38;2;17;34;51;48;2;68;85;102m中");
    color.write("文\x1b[0m!\r\n2\r\n3");
    auto runs = color.styledSnapshot();
    assert(runs.size() == 3 && runs[0].text == "x" && runs[1].text == "中文");
    const harmosail::TerminalStyle expected{0x112233, 0x445566, true};
    assert(runs[1].style == expected && runs[2].style == harmosail::TerminalStyle{});
    assert(runs[2].text == "!\n2\n3");
    color.write("\r\x1b[38;5;196m9\x1b[0m");
    assert(color.styledSnapshot().back().style.foreground == 0xff0000);
    assert(color.snapshot() == "x中文!\n2\n9");
    color.write("\x1b[2J\x1b[H\x1b[44m\x1b[K");
    assert(color.styledSnapshot().back().style.background >= 0);
    for (int i = 0; i < 4000; ++i) screen.write("123456789012345678\r\n");
    assert(screen.snapshot().size() <= 48000 + 3 * 21);
}
