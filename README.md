# CShips

**CShips** is a classic Polish-language console Battleship game originally written in C++ for Windows (`CShips.exe`), now ported to a **~16 KB WebAssembly** module (`~6.5 KB` gzipped) with a zero-dependency Web Component so it can be embedded cleanly on any website.

> Want to understand how the C++ → WebAssembly port works under the hood (and every bug fixed along the way)? Read [`WASM_PORT_GUIDE.md`](WASM_PORT_GUIDE.md) or the Polish step-by-step runbook [`RUNBOOK_WASM_PL.md`](RUNBOOK_WASM_PL.md).

---

## Features & Functionalities

### Gameplay
- **10×10 Player vs. Bot Battleship** (`A–J` × `0–9`) with a 9-ship fleet (17 cells total):
  - `3 ×` 1-cell ship (`&`)
  - `2 ×` 2-cell vertical ship (`v`)
  - `1 ×` 3-cell vertical ship (`V`)
  - `2 ×` 2-cell horizontal ship (`<<`)
  - `1 ×` 3-cell horizontal ship (`>>>`)
- **Interactive Ship Placement:** Live highlighted cursor preview (white when valid, red when overlapping), with toggle-to-remove support and edge-safe clamping.
- **Scoring System:** Starts at `200` points:
  - Sink 1-cell ship: `+1`
  - Sink 2-cell ship: `+2`
  - Sink 3-cell ship: `+5`
  - Player miss: `-1`
  - Bot hits your ship: `-3`
- **Save & Continue (`KONTYNUUJ`):** Pause anytime with `Esc` and save your exact board state, ship coordinates, cursor position, and score in the original `cships.csh` format (stored in `localStorage` on the web—even compatible with the original repo's `cships.csh`).
- **Top-10 High Scores (`NAJLEPSZE WYNIKI`):** Persisted in `hsc.csh` format (`localStorage` on the web, pre-seeded with the original repository's historical scores) and sorted descending with player names preserved.
- **Built-in Secret Console (`` ` ``):**
  - `/cheat` — Toggles cheat radar (highlights enemy ship cells green when hovered)
  - `/win` — Instantly win the current match
  - `/lose` — Instantly forfeit the current match
  - `/hscr` — Clear saved high scores

### WebAssembly & Web Embed
- **Tiny Standalone Binary:** Compiled directly from freestanding C++17 with `clang++ --target=wasm32` (`~16 KB` raw, `~6.5 KB` gzipped — zero Emscripten runtime bloat).
- **Drop-in `<cships-game>` Web Component:** Encapsulated in Shadow DOM so host-site CSS never breaks the console and component styles never leak out.
- **Full Input Support:**
  - Keyboard: `Arrow keys` / `WASD`, `Enter` / `Space`, `Esc`, `` ` `` (scoped to component focus so it never hijacks page scroll)
  - Mouse: Hover & click directly on menu options, ship placement cells, and radar targets
  - Mobile / Touch: Automatic compact touch D-pad & on-screen keyboard bridge for entering high-score names and console commands
- **Authentic Console Look:** Renders the original Windows Console 16-color attribute palette (`SetConsoleTextAttribute` codes) onto a Retina-scaled `<canvas>`.

---

## Embed on Your Website

Copy [`web/cships.wasm`](web/cships.wasm) and [`web/cships-terminal.js`](web/cships-terminal.js) onto your site (for example, into `/cships/`), then add two lines to any HTML page or template:

```html
<script type="module" src="/cships/cships-terminal.js"></script>
<cships-game></cships-game>
```

If `cships.wasm` is hosted at a different path or CDN, pass the `src` attribute:

```html
<cships-game src="https://example.com/assets/cships.wasm"></cships-game>
```

---

## Run Locally

Serve the `web/` directory over HTTP (browsers block `fetch()` for `.wasm` over `file://`):

```bash
python3 -m http.server 8080 --directory web
# or
npx serve web
```

Then open `http://localhost:8080`.

---

## Rebuild the WebAssembly Binary

Requires LLVM (`clang` + `lld` / `wasm-ld`):

```bash
# Ubuntu / Debian
sudo apt install clang lld

# macOS (Homebrew)
brew install llvm
```

Compile `wasm/cships_wasm.cpp` → `web/cships.wasm`:

```bash
./wasm/build.sh
```

---

## Key Memory & Performance Fixes (vs. Original C++)

The original Windows source in [`src/`](src/) is preserved as-is for history. The WebAssembly port in [`wasm/cships_wasm.cpp`](wasm/cships_wasm.cpp) fixes the most notable bugs simply:

- **Late-game bot freeze / stall (`shotCOM`):** The original called `srand(time(NULL))` inside an unbounded `for(;;)` loop and only skipped misses (`== 1`), not hits (`== 2`), causing multi-second 100% CPU freezes as empty spaces ran out. Fixed with a single-seeded PRNG and a single-pass `free_cells[100]` selector that picks uniformly in guaranteed O(1) time even with 1 or 0 cells left.
- **Buffer overflow in `lokal` init (`src/CShips.cpp`):** Fixed `b < 7` (overflowing size-6 dimension) and `e < 1` (leaving half of the array uninitialized).
- **Out-of-bounds reads/writes during ship placement (`src/funkcje.cpp`):** Fixed `t[a+2][b]` reading `t[10][b]` when `a == 8` in `rozstawCOM()`, and added cursor clamping before rendering/placement in `rozstawP()` to prevent negative array indexing (`p[-1][j]`, `p[i][-2]`).
- **High-score sorting & state resets:** Fixed `wyniki()` sorting scores without moving player names alongside them, and reset `points = 200` cleanly on every new game.

---

## Repository Structure

```text
.
├── README.md              # You are here
├── WASM_PORT_GUIDE.md     # Plain-English WebAssembly guide & bug-fix walkthrough
├── wasm/
│   ├── cships_wasm.cpp    # Bug-fixed freestanding C++17 WebAssembly port
│   └── build.sh           # Clang -> wasm32 build script
├── web/
│   ├── cships.wasm        # Compiled 16 KB WebAssembly binary
│   ├── cships-terminal.js # Zero-dependency <cships-game> Web Component
│   └── index.html         # Standalone demo & embed snippet page
├── src/                   # Original Windows C++ console source (preserved)
│   ├── CShips.cpp
│   └── funkcje.cpp
├── CShips.exe             # Original Windows binary
├── Cships.ico             # Original icon
├── cships.csh             # Original saved game file
└── hsc.csh                # Original high scores file
```
