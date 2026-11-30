# Porting CShips to WebAssembly — A Plain-English Guide for Web Developers

Welcome back to **CShips**! Your original Windows console C++ game ([`src/CShips.cpp`](src/CShips.cpp) and [`src/funkcje.cpp`](src/funkcje.cpp)) is untouched for history, and the new WebAssembly port lives in:

```text
wasm/
  cships_wasm.cpp     ← Bug-fixed, browser-friendly C++ port
  build.sh            ← One-command Clang -> .wasm build script
web/
  cships.wasm         ← The compiled WebAssembly binary (~16 KB raw, ~6.5 KB gzipped)
  cships-terminal.js  ← Drop-in <cships-game> Web Component (zero dependencies)
  index.html          ← Ready-to-host demo & embed snippet
```

Fun fact: `web/cships.wasm` is **16 KB** raw (**6.5 KB** gzipped) — smaller than the original `CShips.exe` (42 KB) and even smaller than `Cships.ico` (17 KB).

---

## 1. WebAssembly in 60 Seconds (Web Dev Mental Model)

If you know JavaScript, `ArrayBuffer`, and ES modules, you already know 90% of WebAssembly.

Think of a `.wasm` file as a **compiled ES module** with three rules:

1. **It has exports (C++ -> JS):** Just like `export function init()`, the C++ code exports functions (`init`, `handle_key`, `handle_cell_click`, etc.) that JavaScript calls directly.
2. **It has imports (JS -> C++):** WebAssembly has **zero direct access** to the DOM, `fetch`, `localStorage`, or `console.log`. If C++ wants to save a file to `localStorage`, JS passes callback functions into `WebAssembly.instantiateStreaming(fetch(...), imports)`.
3. **It has one big `ArrayBuffer` ("linear memory"):** All of C++'s variables, arrays, and strings live inside one contiguous `ArrayBuffer` exported as `instance.exports.memory`.
   - WebAssembly functions can only pass **numbers** (integers/floats) across the JS boundary — not JS strings or objects.
   - To share text or screen data, C++ returns a **pointer** (literally just a byte offset integer in that `ArrayBuffer`), and JS creates a zero-copy `new Uint8Array(memory.buffer, ptr, length)` view over it!

That's the entire mental model. No magic, no runtime VM to learn.

---

## 2. Why Clang (`wasm32`) Instead of Emscripten?

When people Google "C++ to WebAssembly", they usually hit **Emscripten** first. Emscripten is great when porting huge legacy C++ engines (like Doom or FFmpeg) that depend on POSIX filesystems, SDL, or OpenGL — it generates a large JavaScript "glue" file that emulates a mini-OS in the browser.

For CShips (~700 lines of pure game logic), we took a cleaner route: **compiling directly with standard `clang++ --target=wasm32 -nostdlib`**:

- **Tiny output:** 16 KB `.wasm` instead of 150–300 KB of Emscripten runtime + glue code.
- **Readable JS:** Instead of 4,000 lines of generated boilerplate, [`web/cships-terminal.js`](web/cships-terminal.js) calls the browser's native `WebAssembly.instantiateStreaming()` directly in ~35 lines.
- **Easy rebuilds:** Only needs `clang` + `lld` (no 1 GB Emscripten SDK install).

---

## 3. How We Adapted a Windows Console App to the Browser

The original `CShips.cpp` used three Windows-only concepts that don't exist in a browser:

### A. Blocking Input (`getch()`, `cin.get()`, `getline()`) -> Event-Driven State Machine
In a Windows console `.exe`, `getch()` pauses the entire program until a key is pressed. In a browser, WebAssembly shares the **main UI thread** with JavaScript — a `while (true)` loop waiting for a key would freeze the whole tab!

So in [`wasm/cships_wasm.cpp`](wasm/cships_wasm.cpp), every place the original code waited for input became an explicit enum state (`STATE_MENU`, `STATE_PLACE`, `STATE_PLAY`, `STATE_TURN_RESULT`, `STATE_CONFIRM_QUIT`, `STATE_CONFIRM_SAVE`, `STATE_CONSOLE`, `STATE_GAME_OVER`, `STATE_HIGHSCORES`):

1. User presses a key (or clicks a cell) in the browser.
2. JS calls `wasm.handle_key(keyCode, charCode)` (or `handle_cell_click(row, col)`).
3. C++ updates game state, redraws the virtual screen buffer, and returns immediately in microseconds.
4. JS repaints the `<canvas>`.

### B. Win32 Console Colors (`SetConsoleTextAttribute`) -> Shared Memory Screen Buffer
Instead of calling `<windows.h>`, C++ maintains two tiny flat arrays in Wasm linear memory:
- `uint8_t screen_chars[27 * 64]` — the ASCII characters (`~`, `&`, `v`, `V`, `<`, `>`, `X`, Polish text)
- `uint8_t screen_attrs[27 * 64]` — the **exact same Windows Console color attribute bytes** from your original code (`7` = white, `2` = green, `1` = blue, `9` = bright blue, `12` = red, `240` = inverted cursor, `64` = `BACKGROUND_RED`, `32` = `BACKGROUND_GREEN`).

After every event, JS grabs a `Uint8Array` view over both arrays and draws the 64×27 grid onto a Retina-scaled `<canvas>` in under 0.2ms.

### C. File I/O (`cships.csh` & `hsc.csh`) -> `localStorage` via JS Imports
C++ still serializes saves and high scores in your **exact original text format** (the original `cships.csh` from this repo literally loads directly into the Wasm port!). Instead of `ofstream`/`fstream`, C++ calls two tiny JS callbacks:

- `js_save_storage(slot, ptr, len)` -> JS decodes `Uint8Array(memory.buffer, ptr, len)` with `TextDecoder` and calls `localStorage.setItem(...)`.
- `js_load_storage(slot, ptr, maxLen)` -> JS reads `localStorage.getItem(...)`, encodes with `TextEncoder`, copies bytes into `memory.buffer` at `ptr`, and returns the byte count.

High scores are even pre-seeded with your original [`hsc.csh`](hsc.csh) entries (`Worie 199`, `win 195`, `Worie 192`, `WORIE 169`).

---

## 4. Memory & Performance Bugs Fixed from the Original Source

Every developer who reads their own old C++ code smiles at these — here are the exact issues we found and fixed simply during the port:

| # | Original Location | What Happened | Simple Fix |
|---|---|---|---|
| **1** | `src/CShips.cpp:21–31` | **Buffer overflow + partial init:** `lokal` is declared as `int lokal[2][6][3][3][2]`, but the zeroing loop ran `b < 7` (writing past the end of `lokal` into neighboring globals!) and `e < 1` (never clearing index `1` of the last dimension). | Replaced with `memset(lokal, 0, sizeof(lokal))`. |
| **2** | `src/funkcje.cpp:81` | **Out-of-bounds read:** When placing COM ship #2, `if (t[a][b]==0 && (a<9 && t[a+1][b]==0) && (t[a+2][b]==0))` accessed `t[10][b]` whenever `a == 8`. | Ship #2 is 2 cells tall, so checked `a < 9 && t[a][b] == 0 && t[a+1][b] == 0`. |
| **3** | `src/funkcje.cpp:236–271, 312–322` | **Negative-index OOB reads/writes:** During ship placement (`rozstawP()`), cursor clamping (`pozycja[0] < 2`, etc.) ran *after* drawing and *after* advancing `statek`. Placing your last 1x1 ship on row 0 switched to ship #2 and immediately read `p[-1][j]` (and pressing Enter wrote out of bounds!). | Added `clamp_placement_cursor()` before rendering and immediately on every ship transition, plus explicit bounds checks. |
| **4** | `src/funkcje.cpp:61, 566` | **100% CPU busy-wait freeze:** `srand(time(NULL))` was called *inside* `shotCOM()`'s `for(;;)` retry loop! Whenever the AI picked an already-shot cell, it re-seeded with the same 1-second timestamp and generated the **exact same coordinate millions of times per second** until the clock ticked to the next second. Same issue in `rozstawCOM()` caused identical RNG sequences per ship type. | Replaced with a fast xorshift32 PRNG seeded **once** in `init(seed)` from JS entropy. A full 100-shot game now runs in **~1 ms**. |
| **5** | `src/funkcje.cpp:568` | **AI stalling late-game & re-shooting hit cells:** `shotCOM()` only skipped misses (`plan[0][a][b] == 1`), not hits (`== 2`), and relied on an unbounded random retry loop that got worse as empty spaces ran out. | Collect all unshot cells (`plan[0][i][j] == 0`) into a small `free_cells[100]` array in one pass and pick uniformly at random — zero retries, guaranteed O(1) instant completion even when 1 or 0 cells remain. |
| **6** | `src/funkcje.cpp:671–710` | **Mismatched high score names:** `wyniki()` sorted `WYNIK[0]` into `WYNIK[1]` without moving `GRACZ[0]`, scrambling which player owned which score. | Store `{name, score}` structs and insertion-sort them together descending. |
| **7** | `src/CShips.cpp:15, 35–45` | **State & cleanup:** `points` wasn't reset to `200` on new games; `PLAYER[i]`/`SCORE[i]` were cleared 100x inside the nested `10×10` loop; unused `g` and `gCOM` arrays removed; `KONTYNUUJ` now shows `"Brak zapisanej gry!"` instead of instant-winning on empty boards. | Clean `reset_game_state()` and validated save loading. |

---

## 5. How to Put CShips on Your Website

### Option A: Drop-in Web Component (Recommended — works anywhere)

1. Copy just **two files** onto your website (e.g. into `/public/cships/` or `/assets/cships/`):
   - `web/cships.wasm`
   - `web/cships-terminal.js`
2. Add two lines to any HTML page, blog post, Markdown file, Astro/Next.js/Hugo template:

```html
<script type="module" src="/cships/cships-terminal.js"></script>
<cships-game></cships-game>
```

Because `<cships-game>` uses **Shadow DOM**:
- Your website's CSS will never accidentally break the console layout.
- The component's styles will never leak onto your website.
- If `cships.wasm` lives somewhere else (e.g. a CDN), pass `<cships-game src="https://cdn.example.com/cships.wasm"></cships-game>`.
- Keyboard capture is scoped to when the console is focused, so arrow keys won't hijack page scrolling while visitors read your article.
- Visitors can also play with a mouse or touch (a mobile D-pad appears automatically on touch/narrow screens).

### Option B: Host the Standalone Showcase Page

Upload the entire `web/` folder (`index.html`, `cships-terminal.js`, `cships.wasm`) directly to GitHub Pages, Cloudflare Pages, Netlify, or any static web server.

> **MIME type note:** Most modern hosts automatically serve `.wasm` as `application/wasm` (which enables streaming compilation). Even if an older server sends `application/octet-stream`, `cships-terminal.js` automatically falls back to `ArrayBuffer` instantiation so it still works everywhere.

---

## 6. Testing Locally & Rebuilding the `.wasm`

Because browsers block `fetch()` over `file://` URLs, serve `web/` with any local HTTP server:

```bash
# Python (built-in on macOS/Linux)
python3 -m http.server 8080 --directory web

# Or Node.js
npx serve web
```

Then open `http://localhost:8080` in your browser.

### Rebuilding after editing `wasm/cships_wasm.cpp`

Install LLVM (`clang` + `lld`) once:
- **Ubuntu/Debian:** `sudo apt install clang lld`
- **macOS:** `brew install llvm` (then put `$(brew --prefix llvm)/bin` on your `PATH`)
- **Windows:** `winget install LLVM.LLVM`

Then run:

```bash
./wasm/build.sh
```

That recompiles `wasm/cships_wasm.cpp` into `web/cships.wasm` in under a second with `-Wall -Wextra -Werror`.
