/**
 * <cships-game> — Zero-dependency Web Component wrapper for CShips (WebAssembly)
 *
 * Embed on any webpage with two lines:
 *   <script type="module" src="./cships-terminal.js"></script>
 *   <cships-game></cships-game>
 *
 * Optional attributes:
 *   src="./cships.wasm"   Custom URL to the compiled .wasm binary
 */

const STORAGE_PREFIX = "cships:";
const STORAGE_KEYS = ["cships.csh", "hsc.csh"];

// Authentic historical high scores from the original repository's hsc.csh
const DEFAULT_HIGHSCORES = "Worie\t199\nWorie\t192\nwin\t195\nWORIE\t169\n";

// Classic Windows Console 16-color palette (tuned for crisp legibility on dark displays)
const CONSOLE_PALETTE = [
  "#0C0E12", // 0  Black
  "#3B78FF", // 1  Blue (water '~' — brightened from #0000AA for readability)
  "#22C55E", // 2  Green (player ships & hit confirmations)
  "#06B6D4", // 3  Cyan
  "#B91C1C", // 4  Dark Red (BACKGROUND_RED)
  "#A855F7", // 5  Magenta
  "#CA8A04", // 6  Dark Yellow
  "#D4D4D8", // 7  Light Gray (default white() text)
  "#52525B", // 8  Dark Gray
  "#60A5FA", // 9  Bright Blue (enemy miss 'X')
  "#4ADE80", // 10 Bright Green
  "#22D3EE", // 11 Bright Cyan
  "#F87171", // 12 Bright Red (enemy hits & danger)
  "#E879F9", // 13 Bright Magenta
  "#FACC15", // 14 Bright Yellow
  "#F4F4F5", // 15 Bright White (inverted cursor background)
];

// GameState enum values mirrored from wasm/cships_wasm.cpp
const STATE_CONSOLE = 6;
const STATE_GAME_OVER = 7;

// Key codes matching the original getch() constants in src/funkcje.cpp
const KEY_UP = 72;
const KEY_DOWN = 80;
const KEY_LEFT = 75;
const KEY_RIGHT = 77;
const KEY_ENTER = 13;
const KEY_ESC = 27;
const KEY_BACKTICK = 96;
const KEY_BACKSPACE = 8;
const KEY_SPACE = 32;

const TEMPLATE = document.createElement("template");
TEMPLATE.innerHTML = `
  <style>
    :host {
      display: block;
      width: 100%;
      max-width: 760px;
      font-family: ui-monospace, "Cascadia Mono", "JetBrains Mono", "SFMono-Regular", Menlo, Consolas, monospace;
      color: #e4e4e7;
      user-select: none;
      -webkit-user-select: none;
    }

    .frame {
      background: #14161a;
      border: 1px solid #2a2d35;
      border-radius: 10px;
      overflow: hidden;
      box-shadow: 0 18px 48px rgba(0, 0, 0, 0.45), inset 0 1px 0 rgba(255, 255, 255, 0.04);
      transition: border-color 140ms ease;
    }

    .frame:focus-within {
      border-color: #4b5563;
    }

    .titlebar {
      display: flex;
      align-items: center;
      justify-content: space-between;
      gap: 12px;
      padding: 10px 14px;
      background: #1b1e24;
      border-bottom: 1px solid #262932;
      font-size: 12px;
      letter-spacing: 0.02em;
    }

    .title-left {
      display: flex;
      align-items: center;
      gap: 10px;
      min-width: 0;
    }

    .prompt-icon {
      display: inline-flex;
      align-items: center;
      justify-content: center;
      width: 20px;
      height: 18px;
      border-radius: 3px;
      background: #0c0e12;
      border: 1px solid #323642;
      color: #a1a1aa;
      font-size: 10px;
      font-weight: 700;
      flex-shrink: 0;
    }

    .title-text {
      color: #d4d4d8;
      font-weight: 600;
      white-space: nowrap;
      overflow: hidden;
      text-overflow: ellipsis;
    }

    .title-right {
      display: flex;
      align-items: center;
      gap: 8px;
      flex-shrink: 0;
    }

    .hud-stat {
      font-size: 11px;
      color: #a1a1aa;
      padding: 3px 7px;
      background: #111318;
      border: 1px solid #272a33;
      border-radius: 4px;
      font-variant-numeric: tabular-nums;
    }

    .hud-stat strong {
      color: #e4e4e7;
      font-weight: 600;
    }

    .cheat-tag {
      display: none;
      font-size: 10px;
      font-weight: 700;
      color: #22c55e;
      background: rgba(34, 197, 94, 0.12);
      border: 1px solid rgba(34, 197, 94, 0.35);
      border-radius: 4px;
      padding: 3px 6px;
      letter-spacing: 0.05em;
    }

    .cheat-tag.active {
      display: inline-block;
    }

    .btn {
      appearance: none;
      background: #232730;
      color: #d4d4d8;
      border: 1px solid #343946;
      border-radius: 5px;
      padding: 4px 8px;
      font: inherit;
      font-size: 11px;
      cursor: pointer;
      transition: background 120ms ease, color 120ms ease, border-color 120ms ease;
    }

    .btn:hover {
      background: #2d323e;
      color: #ffffff;
      border-color: #4b5263;
    }

    .btn:active {
      transform: translateY(1px);
    }

    .screen-wrap {
      position: relative;
      background: #0c0e12;
      padding: 14px 16px;
      outline: none;
      cursor: pointer;
    }

    canvas {
      display: block;
      width: 100%;
      height: auto;
      image-rendering: crisp-edges;
    }

    .focus-hint {
      position: absolute;
      right: 14px;
      bottom: 10px;
      font-size: 11px;
      color: #71717a;
      background: rgba(12, 14, 18, 0.85);
      padding: 3px 8px;
      border-radius: 4px;
      border: 1px solid #27272a;
      pointer-events: none;
      transition: opacity 160ms ease;
    }

    .screen-wrap:focus .focus-hint {
      opacity: 0;
    }

    .status-bar {
      display: flex;
      flex-wrap: wrap;
      align-items: center;
      justify-content: space-between;
      gap: 8px 16px;
      padding: 9px 14px;
      background: #17191f;
      border-top: 1px solid #242730;
      font-size: 11px;
      color: #8e929f;
    }

    .keys {
      display: flex;
      flex-wrap: wrap;
      align-items: center;
      gap: 10px;
    }

    .key-item {
      display: inline-flex;
      align-items: center;
      gap: 5px;
    }

    kbd {
      display: inline-block;
      padding: 1px 5px;
      font: inherit;
      font-size: 10px;
      color: #d4d4d8;
      background: #22252e;
      border: 1px solid #353945;
      border-radius: 3px;
    }

    .mobile-input {
      position: absolute;
      opacity: 0;
      pointer-events: none;
      width: 1px;
      height: 1px;
      left: 0;
      top: 0;
    }

    .touch-pad {
      display: none;
      padding: 10px 14px 12px;
      background: #14161a;
      border-top: 1px solid #242730;
      justify-content: space-between;
      align-items: center;
      gap: 12px;
    }

    .dpad {
      display: grid;
      grid-template-columns: repeat(3, 38px);
      grid-template-rows: repeat(2, 34px);
      gap: 4px;
    }

    .dpad .btn {
      padding: 0;
      font-size: 14px;
      display: flex;
      align-items: center;
      justify-content: center;
    }

    .dpad .up    { grid-column: 2; grid-row: 1; }
    .dpad .left  { grid-column: 1; grid-row: 2; }
    .dpad .down  { grid-column: 2; grid-row: 2; }
    .dpad .right { grid-column: 3; grid-row: 2; }

    .actions {
      display: flex;
      gap: 8px;
    }

    .actions .btn {
      padding: 9px 14px;
      font-size: 12px;
      font-weight: 600;
    }

    .actions .btn-primary {
      background: #22c55e;
      color: #090d0b;
      border-color: #16a34a;
    }

    .actions .btn-primary:hover {
      background: #4ade80;
      color: #090d0b;
    }

    @media (hover: none) and (pointer: coarse), (max-width: 560px) {
      .touch-pad {
        display: flex;
      }
      .screen-wrap {
        padding: 10px;
      }
    }

    .error-banner {
      padding: 20px;
      color: #f87171;
      font-size: 13px;
      line-height: 1.5;
    }
  </style>

  <div class="frame">
    <div class="titlebar">
      <div class="title-left">
        <span class="prompt-icon">C:\</span>
        <span class="title-text">CShips.exe — WebAssembly</span>
      </div>
      <div class="title-right">
        <span class="cheat-tag" id="cheatTag">CHEAT</span>
        <span class="hud-stat">PTS <strong id="ptsVal">200</strong></span>
        <button class="btn" id="btnConsole" type="button" title="Open cheat console (\`)">Console</button>
        <button class="btn" id="btnReset" type="button" title="Restart game">Restart</button>
      </div>
    </div>

    <div class="screen-wrap" id="screenWrap" tabindex="0" role="application" aria-label="CShips Console Game">
      <canvas id="canvas"></canvas>
      <span class="focus-hint" id="focusHint">Click to play</span>
      <input class="mobile-input" id="mobileInput" type="text" autocomplete="off" autocapitalize="off" spellcheck="false" />
    </div>

    <div class="touch-pad" aria-label="Touch controls">
      <div class="dpad">
        <button class="btn up"    data-key="72" type="button" aria-label="Up">&#9650;</button>
        <button class="btn left"  data-key="75" type="button" aria-label="Left">&#9664;</button>
        <button class="btn down"  data-key="80" type="button" aria-label="Down">&#9660;</button>
        <button class="btn right" data-key="77" type="button" aria-label="Right">&#9654;</button>
      </div>
      <div class="actions">
        <button class="btn" data-key="27" type="button">ESC</button>
        <button class="btn btn-primary" data-key="13" type="button">ENTER</button>
      </div>
    </div>

    <div class="status-bar">
      <div class="keys">
        <span class="key-item"><kbd>&uarr;&darr;&larr;&rarr;</kbd> Move</span>
        <span class="key-item"><kbd>Enter</kbd> Select / Fire</span>
        <span class="key-item"><kbd>Esc</kbd> Pause / Save</span>
        <span class="key-item"><kbd>\`</kbd> Console</span>
      </div>
      <span>Mouse &amp; keyboard supported</span>
    </div>
  </div>
`;

class CShipsGame extends HTMLElement {
  constructor() {
    super();
    this.attachShadow({ mode: "open" });
    this.shadowRoot.appendChild(TEMPLATE.content.cloneNode(true));

    this._api = null;
    this._memory = null;
    this._cols = 64;
    this._rows = 27;
    this._cellW = 11;
    this._cellH = 19;
    this._decoder = new TextDecoder("ascii");
    this._encoder = new TextEncoder();

    this._screenWrap = this.shadowRoot.getElementById("screenWrap");
    this._canvas = this.shadowRoot.getElementById("canvas");
    this._ctx = this._canvas.getContext("2d");
    this._ptsVal = this.shadowRoot.getElementById("ptsVal");
    this._cheatTag = this.shadowRoot.getElementById("cheatTag");
    this._mobileInput = this.shadowRoot.getElementById("mobileInput");
  }

  connectedCallback() {
    this._seedDefaultHighScores();
    this._bindEvents();
    this._loadWasm();
  }

  _seedDefaultHighScores() {
    try {
      const key = STORAGE_PREFIX + STORAGE_KEYS[1];
      if (!localStorage.getItem(key)) {
        localStorage.setItem(key, DEFAULT_HIGHSCORES);
      }
    } catch {
      // Ignore if localStorage is restricted (e.g. sandboxed iframe)
    }
  }

  _resolveWasmUrl() {
    const attr = this.getAttribute("src");
    if (attr) return attr;
    return new URL("./cships.wasm", import.meta.url).href;
  }

  async _loadWasm() {
    const wasmUrl = this._resolveWasmUrl();

    // Host functions provided by JS to C++ (imported under module "env").
    // Wasm linear memory is just an ArrayBuffer — we read/write strings as UTF-8 bytes.
    const imports = {
      env: {
        js_save_storage: (slot, ptr, len) => {
          try {
            const bytes = new Uint8Array(this._memory.buffer, ptr, len);
            const text = new TextDecoder().decode(bytes);
            localStorage.setItem(STORAGE_PREFIX + STORAGE_KEYS[slot], text);
          } catch {
            // Storage unavailable
          }
        },
        js_load_storage: (slot, ptr, maxLen) => {
          try {
            const text = localStorage.getItem(STORAGE_PREFIX + STORAGE_KEYS[slot]) || "";
            const encoded = this._encoder.encode(text);
            const n = Math.min(encoded.length, maxLen);
            new Uint8Array(this._memory.buffer, ptr, n).set(encoded.subarray(0, n));
            return n;
          } catch {
            return 0;
          }
        },
      },
    };

    try {
      let result;
      if (WebAssembly.instantiateStreaming) {
        try {
          result = await WebAssembly.instantiateStreaming(fetch(wasmUrl), imports);
        } catch {
          // Fallback if host server sends wrong MIME type (not application/wasm)
          const res = await fetch(wasmUrl);
          if (!res.ok) throw new Error(`HTTP ${res.status} loading ${wasmUrl}`);
          result = await WebAssembly.instantiate(await res.arrayBuffer(), imports);
        }
      } else {
        const res = await fetch(wasmUrl);
        if (!res.ok) throw new Error(`HTTP ${res.status} loading ${wasmUrl}`);
        result = await WebAssembly.instantiate(await res.arrayBuffer(), imports);
      }

      this._api = result.instance.exports;
      this._memory = this._api.memory;
      this._cols = this._api.get_screen_cols();
      this._rows = this._api.get_screen_rows();

      this._setupCanvas();

      // Seed C++ PRNG once with browser entropy
      const seed = ((Date.now() & 0xffffffff) ^ ((Math.random() * 0xffffffff) >>> 0)) >>> 0;
      this._api.init(seed);
      this._paint();
    } catch (err) {
      this._screenWrap.innerHTML = `<div class="error-banner">Could not load CShips WebAssembly binary (${wasmUrl}).<br>${err.message}<br><br>Note: Serve over HTTP (not file://) so fetch() can load the .wasm file.</div>`;
    }
  }

  _setupCanvas() {
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const logicalW = this._cols * this._cellW;
    const logicalH = this._rows * this._cellH;
    this._canvas.width = logicalW * dpr;
    this._canvas.height = logicalH * dpr;
    this._ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    this._ctx.textBaseline = "top";
  }

  _paint() {
    if (!this._api || !this._memory) return;

    const cols = this._cols;
    const rows = this._rows;
    const charsPtr = this._api.get_screen_chars_ptr();
    const attrsPtr = this._api.get_screen_attrs_ptr();

    // Direct zero-copy views into WebAssembly linear memory!
    const chars = new Uint8Array(this._memory.buffer, charsPtr, cols * rows);
    const attrs = new Uint8Array(this._memory.buffer, attrsPtr, cols * rows);

    const ctx = this._ctx;
    const cw = this._cellW;
    const ch = this._cellH;

    ctx.fillStyle = CONSOLE_PALETTE[0];
    ctx.fillRect(0, 0, cols * cw, rows * ch);

    ctx.font = '15px ui-monospace, "Cascadia Mono", "JetBrains Mono", Menlo, Consolas, monospace';

    for (let r = 0; r < rows; r++) {
      const rowOffset = r * cols;
      const y = r * ch;
      for (let c = 0; c < cols; c++) {
        const idx = rowOffset + c;
        const attr = attrs[idx];
        const code = chars[idx];

        const fgIdx = attr & 0x0f;
        const bgIdx = (attr >> 4) & 0x0f;
        const x = c * cw;

        if (bgIdx !== 0) {
          ctx.fillStyle = CONSOLE_PALETTE[bgIdx];
          ctx.fillRect(x, y, cw, ch);
        }

        if (code > 32) {
          // Ensure crisp foreground text when Windows BACKGROUND_RED / BACKGROUND_GREEN
          // (which have fgIdx=0 black in Win32) is used on dark red/green backgrounds.
          if ((bgIdx === 4 || bgIdx === 2) && fgIdx === 0) {
            ctx.fillStyle = "#FFFFFF";
          } else {
            ctx.fillStyle = CONSOLE_PALETTE[fgIdx];
          }
          ctx.fillText(String.fromCharCode(code), x + 1, y + 2);
        }
      }
    }

    // Update subtle HUD telemetry from Wasm exports
    this._ptsVal.textContent = String(this._api.get_points());
    this._cheatTag.classList.toggle("active", this._api.get_cheats() === 1);

    // Focus hidden mobile text input when text entry is expected on touch devices
    const st = this._api.get_state();
    if ((st === STATE_CONSOLE || st === STATE_GAME_OVER) && window.matchMedia("(pointer: coarse)").matches) {
      this._mobileInput.focus();
    }
  }

  _sendKey(keyCode, charCode = 0) {
    if (!this._api) return;
    this._api.handle_key(keyCode, charCode);
    this._paint();
  }

  _pointerToCell(clientX, clientY) {
    const rect = this._canvas.getBoundingClientRect();
    const relX = (clientX - rect.left) / rect.width;
    const relY = (clientY - rect.top) / rect.height;
    const col = Math.floor(relX * this._cols);
    const row = Math.floor(relY * this._rows);
    return { row, col };
  }

  _bindEvents() {
    // Keyboard handling scoped to focused console so page scroll isn't hijacked
    this._screenWrap.addEventListener("keydown", (e) => {
      if (!this._api) return;
      const st = this._api.get_state();
      const typing = st === STATE_CONSOLE || st === STATE_GAME_OVER;

      if (e.key === "ArrowUp" || (!typing && (e.key === "w" || e.key === "W"))) {
        e.preventDefault();
        this._sendKey(KEY_UP);
      } else if (e.key === "ArrowDown" || (!typing && (e.key === "s" || e.key === "S"))) {
        e.preventDefault();
        this._sendKey(KEY_DOWN);
      } else if (e.key === "ArrowLeft" || (!typing && (e.key === "a" || e.key === "A"))) {
        e.preventDefault();
        this._sendKey(KEY_LEFT);
      } else if (e.key === "ArrowRight" || (!typing && (e.key === "d" || e.key === "D"))) {
        e.preventDefault();
        this._sendKey(KEY_RIGHT);
      } else if (e.key === "Enter") {
        e.preventDefault();
        this._sendKey(KEY_ENTER);
      } else if (e.key === "Escape") {
        e.preventDefault();
        this._sendKey(KEY_ESC);
      } else if (e.key === "Backspace") {
        e.preventDefault();
        this._sendKey(KEY_BACKSPACE);
      } else if (e.key === "`" || e.key === "~") {
        e.preventDefault();
        this._sendKey(KEY_BACKTICK, 96);
      } else if (e.key === " " && !typing) {
        e.preventDefault();
        this._sendKey(KEY_SPACE, 32);
      } else if (e.key.length === 1 && !e.ctrlKey && !e.metaKey && !e.altKey) {
        e.preventDefault();
        this._sendKey(0, e.key.charCodeAt(0));
      }
    });

    // Hidden mobile input bridge for on-screen keyboards (name / console commands)
    this._mobileInput.addEventListener("input", () => {
      const val = this._mobileInput.value;
      for (const ch of val) {
        this._sendKey(0, ch.charCodeAt(0));
      }
      this._mobileInput.value = "";
    });
    this._mobileInput.addEventListener("keydown", (e) => {
      if (e.key === "Enter") {
        e.preventDefault();
        this._sendKey(KEY_ENTER);
        this._screenWrap.focus();
      } else if (e.key === "Backspace") {
        e.preventDefault();
        this._sendKey(KEY_BACKSPACE);
      } else if (e.key === "Escape") {
        e.preventDefault();
        this._sendKey(KEY_ESC);
        this._screenWrap.focus();
      }
    });

    // Mouse hover & click directly on the virtual console grid
    this._canvas.addEventListener("mousemove", (e) => {
      if (!this._api) return;
      const { row, col } = this._pointerToCell(e.clientX, e.clientY);
      this._api.handle_cell_hover(row, col);
      this._paint();
    });

    this._canvas.addEventListener("click", (e) => {
      this._screenWrap.focus();
      if (!this._api) return;
      const { row, col } = this._pointerToCell(e.clientX, e.clientY);
      this._api.handle_cell_click(row, col);
      this._paint();
    });

    // Titlebar buttons
    this.shadowRoot.getElementById("btnConsole").addEventListener("click", () => {
      this._screenWrap.focus();
      this._sendKey(KEY_BACKTICK, 96);
    });

    this.shadowRoot.getElementById("btnReset").addEventListener("click", () => {
      this._screenWrap.focus();
      if (!this._api) return;
      const seed = ((Date.now() & 0xffffffff) ^ ((Math.random() * 0xffffffff) >>> 0)) >>> 0;
      this._api.init(seed);
      this._paint();
    });

    // Mobile touch D-pad & action buttons
    this.shadowRoot.querySelectorAll(".touch-pad [data-key]").forEach((btn) => {
      btn.addEventListener("click", () => {
        const keyCode = Number(btn.getAttribute("data-key"));
        this._sendKey(keyCode);
      });
    });
  }
}

if (!customElements.get("cships-game")) {
  customElements.define("cships-game", CShipsGame);
}
