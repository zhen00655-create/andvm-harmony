// SPDX-License-Identifier: GPL-2.0-only
import { window } from '@kit.ArkUI';
import { TerminalRun } from 'libharmosail.so';
import { AppPalette, makePalette } from '../theme/Appearance';
import { TerminalSession, TerminalSessions } from '../input/TerminalSessions';
import { TerminalGesture, modifierBit, nextPoint, sideKeyHeight, terminalGrid, terminalText,
  useFullKeyboard, useSideKeyboard } from '../input/TerminalInput';
import { TerminalIme } from '../input/TerminalIme';
import { splitTerminalLine } from '../input/TerminalLine';
import { defaultShortcuts, shortcutList } from '../input/TerminalShortcuts';
import { TerminalKeyboard } from './TerminalKeyboard';

function colorOf(color: number, fallback: string): string {
  return color < 0 ? fallback : '#' + color.toString(16).padStart(6, '0');
}

@Component
export struct MobileTerminal {
  @StorageLink('appPalette') @Watch('paint') palette: AppPalette = makePalette('blue', true);
  @StorageLink('terminalFontSize') @Watch('measure') fontSize: number = 14;
  @StorageLink('terminalShortcuts') @Watch('layoutChanged') shortcuts: string = defaultShortcuts;
  @StorageLink('terminalKeyboardLayout') @Watch('layoutChanged') keyboardLayout: string = 'compact';
  @StorageLink('terminalSwipePages') swipePages: boolean = true;
  @StorageLink('umlForeground') @Watch('pause') foreground: boolean = true;
  @Prop @Watch('pause') blocked: boolean = false;
  @Prop @Watch('refreshFrame') revision: number = 0;
  @Prop @Watch('back') backCount: number = 0;
  session: TerminalSession | undefined = undefined;
  sessions: TerminalSessions | undefined = undefined;
  @State private viewportWidth: number = 0;
  @State private viewportHeight: number = 0;
  @State private compact: boolean = true;
  @State private sideHeight: number = 0;
  @State private cellWidth: number = 8.5;
  @State private lineHeight: number = 21;
  @State private cursorTop: number = 0;
  @State private indent: number = 0;
  @State private gridHeight: number = 21;
  @State private history: TerminalRun[] = [];
  @State private historyVisible: boolean = false;
  @State private historyHeight: number = 0;
  @State private screenText: string = '';
  @State private tracking: boolean = false;
  @State private alternate: boolean = false;
  @State private draft: string = '';
  @State private caretIndex: number = 0;
  @State private editing: boolean = false;
  @State private pc: boolean = false;
  @State private reading: boolean = false;
  @State private paging: boolean = false;
  @State private live: boolean = false;
  @State private modifiers: number = 0;
  @State private locked: number = 0;
  @State private symbols: boolean = false;
  @State @Watch('layoutChanged') private keyboardWidth: number = 0;
  private mounted: boolean = false;
  private ready: boolean = false;
  private restoring: boolean = false;
  private fieldReady: boolean = false;
  private focusOnShow: boolean = false;
  private scroller: Scroller = new Scroller();
  private field: TextAreaController = new TextAreaController();
  private canvas: CanvasRenderingContext2D = new CanvasRenderingContext2D(new RenderingContextSettings(true));
  private swipe: TerminalGesture = new TerminalGesture();
  private keyboardTap: TerminalGesture = new TerminalGesture();
  private ime: TerminalIme = new TerminalIme();
  private resizeTimer: number = -1;
  private focusTimer: number = -1;
  private caretTimer: number = -1;
  private previousHistory: string = '';
  private selecting: boolean = false;
  private imeWindow?: window.Window;
  private imeUp: boolean = false;
  private keyboardHeight = (height: number): void => {
    if (!this.mounted) return;
    if (height === 0 && this.imeUp && this.usable() && !this.pc && !this.reading && !this.live) this.hide();
    this.imeUp = height > 0 && this.editing && !this.pc && !this.live && this.usable();
  };

  aboutToAppear(): void {
    this.mounted = true;
    this.ime.onText = (text: string) => {
      if (this.usable() && this.live && !this.pc && !this.reading) this.insert(text);
    };
    this.ime.onKey = (name: string) => {
      if (this.usable() && this.live && !this.pc && !this.reading) this.action(name);
    };
    this.ime.onHide = () => {
      if (this.usable() && !this.pc && this.live) this.hide();
    };
    this.ime.onFailure = () => {
      if (!this.usable()) return;
      if (!shortcutList(this.shortcuts).includes('Switch')) {
        this.message('系统输入法暂不可用，可在「键盘快捷键」中添加切换键');
        return;
      }
      this.session!.input.pc = true;
      this.syncInput();
      this.message('系统输入法暂不可用，已切换到虚拟键盘');
    };
    this.layoutChanged();
    this.measure();
    this.refreshFrame();
    window.getLastWindow(this.getUIContext().getHostContext()!).then((current: window.Window) => {
      if (!this.mounted) return;
      this.imeWindow = current;
      current.on('keyboardHeightChange', this.keyboardHeight);
    }).catch(() => {});
  }

  aboutToDisappear(): void {
    this.mounted = false;
    this.ready = false;
    if (this.session) this.session.input.paging = false;
    this.stopEditing();
    if (this.resizeTimer >= 0) clearTimeout(this.resizeTimer);
    try { this.imeWindow?.off('keyboardHeightChange', this.keyboardHeight); } catch (_) {}
  }

  private usable(): boolean {
    return this.mounted && !this.blocked && this.foreground && !!this.session && !this.session.exited &&
      (this.session.id === '' || this.sessions?.active() === this.session);
  }

  private message(text: string): void {
    this.getUIContext().getPromptAction().showToast({ message: text });
  }

  private pause(): void {
    if (!this.usable()) {
      this.stopEditing();
      if (this.session) this.session.input.paging = false;
      this.paging = false;
      this.selecting = false;
    }
  }

  private stopEditing(): void {
    if (this.focusTimer >= 0) clearTimeout(this.focusTimer);
    if (this.caretTimer >= 0) clearTimeout(this.caretTimer);
    this.focusTimer = this.caretTimer = -1;
    this.swipe.cancel();
    this.keyboardTap.cancel();
    this.imeUp = false;
    this.restoring = false;
    this.focusOnShow = false;
    this.ime.setVisible(false);
    if (this.editing) {
      this.editing = false;
      try { this.field.stopEditing(); } catch (_) {}
    }
  }

  private hide(): void {
    if (!this.session || this.reading) return;
    this.session.input.setReading(true);
    this.stopEditing();
    this.syncInput();
  }

  private back(): void {
    if (!this.usable()) return;
    if (this.paging) this.action('Select');
    else if (!this.reading) this.hide();
  }

  private resumeKeyboard(retry: number = 0): void {
    if (this.focusTimer >= 0) clearTimeout(this.focusTimer);
    this.focusOnShow = !this.pc && !this.live && !this.reading && !this.fieldReady;
    if (this.focusOnShow) return;
    this.focusTimer = setTimeout(() => {
      this.focusTimer = -1;
      if (!this.usable() || this.reading || this.pc) return;
      if (this.live) this.ime.setVisible(true);
      else {
        try {
          this.restoring = true;
          this.getUIContext().getFocusController().requestFocus('uml-command');
          this.restoreSelection();
        } catch (_) {
          this.restoring = false;
          if (retry < 3) this.resumeKeyboard(retry + 1);
        }
      }
    }, 40);
  }

  private restoreSelection(): void {
    if (this.live || this.pc || this.reading || !this.usable()) return;
    this.restoring = true;
    if (this.caretTimer >= 0) clearTimeout(this.caretTimer);
    this.caretTimer = setTimeout(() => {
      this.caretTimer = -1;
      if (this.usable() && !this.live && !this.pc && !this.reading) {
        const input = this.session!.input;
        if (this.editing && !this.imeUp) this.ime.showForEditor();
        try {
          if (input.start === input.end) this.field.caretPosition(input.start);
          else this.field.setTextSelection(input.start, input.end);
        } catch (_) {}
      }
      this.restoring = false;
    }, 48);
  }

  private fullKeyboard(): boolean {
    return useFullKeyboard(this.keyboardLayout, this.keyboardWidth);
  }

  private layoutChanged(): void {
    if (!this.session) return;
    this.session.input.applyShortcuts(shortcutList(this.shortcuts), this.fullKeyboard());
    this.syncInput();
  }

  private syncInput(): void {
    const input = this.session!.input;
    this.draft = input.draft;
    this.caretIndex = input.start;
    this.live = input.live;
    this.pc = input.pc;
    this.reading = input.reading;
    this.paging = input.paging;
    this.modifiers = input.mask();
    this.locked = input.locked;
    this.symbols = input.symbols;
  }

  private afterInput(ok: boolean): void {
    if (!ok) {
      this.message('未发送，请检查输入长度、换行或控制字符后重试');
      return;
    }
    const input = this.session!.input;
    const changed = this.draft !== input.draft || this.caretIndex !== input.start;
    this.syncInput();
    if (this.editing && changed) this.restoreSelection();
    this.followCursor();
    this.paint();
  }

  private insert(text: string): void {
    try { this.afterInput(this.session!.input.insert(text)); }
    catch (_) { this.message('输入未发送，请分段重试'); }
  }

  private action(name: string): void {
    if (!this.usable()) return;
    const input = this.session!.input;
    if (this.reading && (name === 'Pager' || name === 'Select')) {
      this.swipe.cancel();
      this.selecting = false;
      this.paging = input.paging = name === 'Pager';
      if (this.paging) {
        this.followCursor();
        this.message('下滑看上页，上滑看下页。点「选字」恢复本地阅读');
      }
      return;
    }
    if (this.reading && this.paging && (name === 'PgUp' || name === 'PgDn' || name === 'Latest')) {
      if (!input.browse(name)) this.message('翻页未发送，请重试');
      return;
    }
    if (name === 'Cursor') {
      this.followCursor();
      return;
    }
    if (name === 'Show') {
      this.swipe.cancel();
      this.selecting = false;
      input.setReading(false);
      this.syncInput();
      this.followCursor();
      this.resumeKeyboard();
      return;
    }
    if (this.reading) return;
    if (name === 'Hide') {
      this.hide();
      return;
    }
    if (modifierBit(name)) {
      input.toggle(name, Date.now());
    } else if (name === 'Switch' || name === 'Mode') {
      this.stopEditing();
      if (name === 'Switch') {
        input.pc = !input.pc;
        input.applyShortcuts(shortcutList(this.shortcuts), this.fullKeyboard());
      } else {
        input.live = !input.live;
        input.consume();
        input.locked = 0;
        this.message(input.live ? '实时输入 · 逐键发送，原草稿保留' : '行输入 · 回车提交');
      }
      this.syncInput();
      this.updateGrid();
      this.resumeKeyboard();
    } else if (name === '#+=' || name === 'ABC') {
      input.symbols = !input.symbols;
    } else {
      try { this.afterInput(input.press(name)); }
      catch (_) { this.message('输入未发送，请分段重试'); }
      return;
    }
    this.syncInput();
    this.paint();
  }

  private measure(): void {
    if (!this.mounted) return;
    const context = this.getUIContext();
    const sample = '0'.repeat(64);
    const width = context.getMeasureUtils().measureText({ textContent: sample,
      fontFamily: 'monospace', fontSize: this.fontSize.toString() + 'vp' });
    this.cellWidth = context.px2vp(width) / sample.length || this.fontSize * 0.61;
    this.lineHeight = Math.ceil(this.fontSize * 1.5);
    this.updateGrid();
    this.resize();
  }

  private resize(): void {
    if (this.resizeTimer >= 0) clearTimeout(this.resizeTimer);
    if (this.viewportWidth < 24 || this.viewportHeight < 2 * this.lineHeight) return;
    this.resizeTimer = setTimeout(() => {
      this.resizeTimer = -1;
      if (!this.mounted || !this.session || this.session.exited) return;
      const grid = terminalGrid(this.viewportWidth, this.viewportHeight, this.cellWidth, this.lineHeight);
      this.sessions!.resize(this.session, grid);
      if (!this.session.id) this.refreshFrame();
    }, 100);
  }

  private refreshFrame(): void {
    if (!this.mounted || !this.session) return;
    const previousLive = this.live;
    const wasOpen = this.editing || this.ime.wanted;
    if (this.session.input.live !== previousLive) {
      this.stopEditing();
      this.syncInput();
      if (wasOpen) this.resumeKeyboard();
    }
    const frame = this.session.frame;
    if (this.alternate !== frame.alternate) {
      this.swipe.cancel();
      this.selecting = false;
      this.session.following = true;
      this.syncInput();
    }
    this.alternate = frame.alternate;
    this.tracking = frame.mouse && this.session.id !== '';
    const history = frame.history.map((run: TerminalRun) => run.text).join('');
    if (this.previousHistory !== history) {
      this.previousHistory = history;
      this.historyVisible = history.length > 0;
      if (!this.historyVisible) this.historyHeight = 0;
      this.history = splitTerminalLine(frame.history).history;
    }
    this.screenText = history + terminalText(frame.cells, frame.cursorRow);
    this.updateGrid();
    this.paint();
  }

  private updateGrid(): void {
    if (!this.session) return;
    const frame = this.session.frame;
    const bottom = frame.cells.length ? frame.cells[frame.cells.length - 1].row : 0;
    const wrap = frame.pendingWrap && !this.live;
    const row = frame.cursorRow + (wrap ? 1 : 0);
    this.gridHeight = this.lineHeight * Math.max(row + 1, frame.alternate || frame.mouse ? frame.rows : bottom + 1);
    this.indent = wrap ? 0 : this.cellWidth * frame.cursorColumn;
    this.cursorTop = this.lineHeight * row;
  }

  private paint(): void {
    if (!this.ready || !this.mounted || !this.session) return;
    const frame = this.session.frame;
    const context = this.canvas;
    context.clearRect(0, 0, context.width, context.height);
    const font = this.fontSize.toString() + 'vp monospace';
    context.textBaseline = 'middle';
    for (const cell of frame.cells) {
      const left = this.cellWidth * cell.column;
      const top = this.lineHeight * cell.row;
      const width = this.cellWidth * cell.width;
      if (cell.background >= 0) {
        context.fillStyle = colorOf(cell.background, this.palette.canvas);
        context.fillRect(left, top, width, this.lineHeight);
      }
      context.font = cell.bold ? 'bold ' + font : font;
      context.fillStyle = colorOf(cell.foreground, this.palette.foreground);
      context.fillText(cell.text, left, top + this.lineHeight / 2, width);
    }
    if (frame.cursorVisible && (this.live || (!this.draft && !this.editing))) {
      context.fillStyle = this.palette.accent;
      context.globalAlpha = 0.75;
      context.fillRect(this.indent, this.cursorTop + 2, this.cellWidth, this.lineHeight - 4);
      context.globalAlpha = 1;
    }
  }

  private followCursor(): void {
    if (!this.session) return;
    this.session.following = true;
    this.layout();
  }

  private layout(): void {
    if (!this.mounted || !this.session) return;
    if (this.session.following) this.scroller.scrollEdge(Edge.Bottom);
    else this.scroller.scrollTo({ xOffset: 0, yOffset: this.session.offset, animation: false });
  }

  private applicationScroll(): boolean {
    return this.reading ? this.paging : this.live && (this.tracking || (this.alternate && this.swipePages));
  }

  private tapForKeyboard(event: TouchEvent): void {
    if (!this.usable() || this.paging || this.selecting || event.touches.length > 1 ||
      event.type === TouchType.Cancel) {
      this.keyboardTap.cancel();
      return;
    }
    const point = event.changedTouches[0] ?? event.touches[0];
    if (!point) return;
    if (event.type === TouchType.Down) {
      this.keyboardTap.start(point.windowX, point.windowY);
    } else if (event.type === TouchType.Move) {
      // Window coordinates keep a scroll under a stationary content point
      // from being mistaken for a tap.
      this.keyboardTap.move(point.windowX, point.windowY, this.lineHeight);
    } else if (event.type === TouchType.Up && this.keyboardTap.finish(point.windowX, point.windowY)) {
      const session = this.session!;
      const y = point.y - 8 + this.scroller.currentOffset().yOffset;
      const onInput = y >= this.historyHeight + this.cursorTop && y < this.historyHeight + this.cursorTop + this.lineHeight;
      if (!session.input.tapToType(session.following, onInput, this.selecting)) return;
      session.input.applyShortcuts(shortcutList(this.shortcuts), this.fullKeyboard());
      if (this.editing) {
        if (!this.imeUp) this.ime.showForEditor();
        return;
      }
      if (this.ime.wanted) return;
      this.syncInput();
      this.followCursor();
      this.resumeKeyboard();
    }
  }

  private sendMouse(horizontal: number, vertical: number, button: number): void {
    if (!this.usable() || !this.tracking || this.reading || !this.live) return;
    const session = this.session!;
    const packet = session.viewport.mouse(Math.floor((vertical - this.historyHeight) / this.lineHeight),
      Math.floor(horizontal / this.cellWidth), button, session.input.mask());
    if (!packet.length) return;
    if (!this.sessions!.sendBytes(packet, session.id)) this.message('输入繁忙，请重试');
    else if (session.input.mask() !== session.input.locked) {
      session.input.consume();
      this.syncInput();
    }
  }

  private touch(event: TouchEvent): void {
    if (!this.applicationScroll() || !this.usable() || event.touches.length > 1 || event.type === TouchType.Cancel) {
      this.swipe.cancel();
      return;
    }
    const point = event.changedTouches[0] ?? event.touches[0];
    if (!point) return;
    if (event.type === TouchType.Down) {
      this.swipe.start(point.x, point.y);
    } else if (event.type === TouchType.Move) {
      const wheel = !this.paging && this.tracking;
      const ticks = this.swipe.move(point.x, point.y, wheel ? this.lineHeight * 1.3 :
        Math.max(55, Math.min(130, this.viewportHeight * 0.2)));
      for (let index = 0; index < Math.abs(ticks); index++) {
        if (wheel) this.sendMouse(point.x, point.y, ticks < 0 ? 4 : 5);
        else this.action(ticks < 0 ? 'PgUp' : 'PgDn');
      }
    } else if (event.type === TouchType.Up && this.swipe.finish(point.x, point.y) && this.tracking && !this.reading) {
      this.sendMouse(point.x, point.y, 1);
    }
  }

  @Builder
  draftField() {
    if (!this.pc && !this.reading) {
      TextArea({ text: this.draft, controller: this.field }).id('uml-command')
        .width('100%').constraintSize({ minHeight: this.lineHeight })
        .padding({ top: 0, right: 0, bottom: 0, left: this.draft ? 0 : this.indent })
        .borderRadius(0).backgroundColor(Color.Transparent)
        .fontFamily('monospace').fontSize(this.fontSize.toString() + 'vp').lineHeight(this.lineHeight)
        .textIndent(this.draft ? this.indent : 0).wordBreak(WordBreak.BREAK_ALL)
        .fontColor(this.palette.foreground).caretColor(this.palette.accent).accessibilityText('终端输入')
        .enabled(!this.blocked).enableKeyboardOnFocus(true).enablePreviewText(false).enterKeyType(EnterKeyType.Go)
        .onAppear(() => {
          this.fieldReady = true;
          if (this.focusOnShow) this.resumeKeyboard();
        })
        .onDisAppear(() => { this.fieldReady = false; })
        .onEditChange((editing: boolean) => {
          this.editing = editing;
          this.paint();
        })
        .onTextSelectionChange((start: number, end: number) => {
          if (!this.restoring && this.usable() && this.editing && !this.pc && !this.live && !this.reading) {
            this.session!.input.select(start, end);
            this.caretIndex = this.session!.input.start;
          }
        })
        .onPaste((text: string, event: PasteEvent) => {
          if (!event.preventDefault) return;
          event.preventDefault();
          if (this.usable() && !this.live && !this.pc && !this.reading)
            this.afterInput(this.session!.input.paste(text));
        })
        .onWillChange((value: EditableTextChangeValue) => {
          if (!this.usable() || this.reading || this.live || this.pc) return false;
          if (!this.modifiers || value.previewText?.value || value.content === this.draft) return true;
          const input = this.session!.input;
          const inserted = value.content.slice(input.start, input.start + 1);
          if (!/^[ -~]$/.test(inserted) ||
            value.content !== this.draft.slice(0, input.start) + inserted + this.draft.slice(input.end)) return true;
          this.insert(inserted);
          return false;
        })
        .onChange((text: string) => {
          if (!this.usable() || this.pc || this.live || this.reading || text === this.draft) return;
          const input = this.session!.input;
          input.setDraft(text, input.end + text.length - this.draft.length);
          input.consume();
          this.syncInput();
          this.followCursor();
          this.paint();
        })
        .onSubmit((_key: EnterKeyType, event: SubmitEvent) => {
          if (!this.usable() || this.reading || this.pc || this.live) return;
          event.keepEditableState();
          this.action('Enter');
        })
        .hitTestBehavior(this.editing || this.draft ? HitTestMode.Default : HitTestMode.None)
        .margin({ top: this.historyHeight + this.cursorTop })
    } else if (this.draft) {
      Text() {
        Span(this.draft.slice(0, this.caretIndex))
        if (!this.reading) {
          Span(this.draft.slice(this.caretIndex, nextPoint(this.draft, this.caretIndex)) || ' ')
            .fontColor(this.palette.onAccent).textBackgroundStyle({ color: this.palette.accent })
        }
        Span(this.draft.slice(this.reading ? this.caretIndex : nextPoint(this.draft, this.caretIndex)))
      }.width('100%').fontFamily('monospace').fontSize(this.fontSize.toString() + 'vp').lineHeight(this.lineHeight)
        .fontColor(this.palette.foreground).textIndent(this.indent).wordBreak(WordBreak.BREAK_ALL)
        .hitTestBehavior(HitTestMode.None)
        .margin({ top: this.historyHeight + this.cursorTop })
    }
  }

  @Builder
  grid() {
    Stack({ alignContent: Alignment.TopStart }) {
      Column() {
        Text() {
          ForEach(this.history, (run: TerminalRun) => {
            Span(run.text)
              .fontColor(colorOf(run.foreground, this.palette.foreground))
              .fontWeight(run.bold ? FontWeight.Bold : FontWeight.Normal)
              .textBackgroundStyle({ color: run.background < 0 ? Color.Transparent : (0xff000000 + run.background) })
          }, (run: TerminalRun, index: number) => index.toString() + JSON.stringify(run))
        }.fontFamily('monospace').fontSize(this.fontSize.toString() + 'vp')
          .lineHeight(this.lineHeight).wordBreak(WordBreak.BREAK_ALL)
          .width('100%').fontColor(this.palette.foreground).copyOption(CopyOptions.None)
          .height(this.historyVisible ? undefined : 0)
          .constraintSize({ minHeight: this.historyVisible ? this.lineHeight : 0 })
          .onSizeChange((_old: SizeOptions, next: SizeOptions) => {
            this.historyHeight = this.historyVisible ? Number(next.height) : 0;
          })
        Canvas(this.canvas).width('100%').height(this.gridHeight)
          .onReady(() => { this.ready = true; this.paint(); })
          .onSizeChange(() => this.paint())
      }.width('100%').hitTestBehavior(HitTestMode.None).accessibilityLevel('no-hide-descendants')
      Text(this.screenText).id('uml-console').fontFamily('monospace').fontSize(this.fontSize.toString() + 'vp')
        .lineHeight(this.lineHeight).width('100%').height(this.historyHeight + this.gridHeight)
        .wordBreak(WordBreak.BREAK_ALL)
        .align(Alignment.TopStart).clip(true).fontColor(Color.Transparent)
        .copyOption(this.applicationScroll() ? CopyOptions.None : CopyOptions.LocalDevice)
        .onTextSelectionChange((start: number, end: number) => {
          this.selecting = start >= 0 && end >= 0 && start !== end;
          if (this.selecting) this.keyboardTap.cancel();
        })
        .onCopy(() => { this.selecting = false; })
        .onTouch((event: TouchEvent) => this.touch(event))
      if (!this.live) { this.draftField() }
    }.width('100%')
  }

  private dockRight(): boolean {
    return this.pc && !this.reading && this.sideHeight > 0;
  }

  build() {
    Flex({ direction: this.dockRight() ? FlexDirection.Row : FlexDirection.Column, alignItems: ItemAlign.Center }) {
      Scroll(this.scroller) {
        Column() {
          this.grid()
        }.width('100%').onSizeChange(() => this.layout())
      }.id('uml-scrollback').width(this.dockRight() ? '50%' : '100%').height(this.dockRight() ? '100%' : undefined)
        .flexBasis(0).flexGrow(1).align(Alignment.TopStart)
        .backgroundColor(this.palette.canvas).padding({ left: 12, right: 12, top: 8, bottom: 6 })
        .enableScrollInteraction(!this.applicationScroll())
        .onTouch((event: TouchEvent) => this.tapForKeyboard(event))
        .onSizeChange((_old: SizeOptions, next: SizeOptions) => {
          this.viewportWidth = Number(next.width) - 24;
          this.viewportHeight = Number(next.height) - 14;
          this.resize();
          this.layout();
        })
        .onWillScroll((_left: number, vertical: number, _state: ScrollState, source: ScrollSource) => {
          if (vertical < 0 && source !== ScrollSource.SCROLLER && source !== ScrollSource.SCROLLER_ANIMATION)
            this.session!.following = false;
        })
        .onDidScroll((_left: number, vertical: number) => {
          const session = this.session!;
          if (!session.following) {
            session.offset = this.scroller.currentOffset().yOffset;
            if (vertical > 0 && this.scroller.isAtEnd()) session.following = true;
          }
        })
      Column() {
        TerminalKeyboard({ shortcuts: this.shortcuts, keyboardWidth: this.keyboardWidth, pc: this.pc, reading: this.reading,
          paging: this.paging, live: this.live, modifiers: this.modifiers, locked: this.locked,
          full: this.fullKeyboard(), symbols: this.symbols, compact: this.compact,
          sideSize: this.dockRight() ? sideKeyHeight(this.sideHeight) : 0,
          disabled: this.blocked || !this.foreground, action: (name: string) => this.action(name) })
      }.width(this.dockRight() ? '50%' : '100%').flexShrink(0)
        // The system IME reduces height but leaves the shortcut bar at full width.
        .onSizeChange((_old: SizeOptions, size: SizeOptions) => {
          this.keyboardWidth = Number(size.width);
        })
    }.width('100%').height('100%').backgroundColor(this.palette.canvas)
      .expandSafeArea([SafeAreaType.SYSTEM], [SafeAreaEdge.BOTTOM])
      .onSizeChange((_old: SizeOptions, size: SizeOptions) => {
        this.compact = Number(size.height) < 510;
        this.sideHeight = useSideKeyboard(Number(size.width), Number(size.height)) ? Number(size.height) : 0;
      })
  }
}
