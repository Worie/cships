# Runbook (PL): Ręczne portowanie CShips (C++) do WebAssembly

Ten runbook prowadzi krok po kroku przez **ręczne przeniesienie oryginalnego kodu C++** (`src/CShips.cpp` + `src/funkcje.cpp`) do działającego modułu WebAssembly (`.wasm`), który można wrzucić na dowolną stronę WWW bez frameworków i bez ciężkiego Emscriptena.

Gotowy wynik wszystkich opisanych kroków znajdziesz w tym repo w katalogach [`wasm/`](wasm/) i [`web/`](web/) (oryginalne pliki w [`src/`](src/) pozostały nietknięte).

---

## 0. Model mentalny WebAssembly (dla web deva)

Zanim dotkniesz kompilatora, zapamiętaj tylko **3 zasady**:

1. **`.wasm` to skompilowany moduł ES** — eksportuje funkcje C++ (`init`, `handle_key`), które wywołujesz normalnie z JS.
2. **Wasm nie ma dostępu do DOM, `fetch`, `localStorage` ani zegara** — wszystko, czego C++ potrzebuje od przeglądarki (np. zapis do `localStorage`), przekazujesz z JS jako callbacki w obiekcie `imports`.
3. **Cała pamięć C++ to jeden `ArrayBuffer` (`instance.exports.memory`)** — przez granicę JS ↔ Wasm przechodzą **tylko liczby** (wskaźnik z C++ to po prostu indeks bajtu w tym `ArrayBuffer`). Teksty i ekran wymieniasz przez `new Uint8Array(memory.buffer, ptr, len)`.

---

## 1. Wymagania wstępne (instalacja narzędzi)

Nie instalujemy Emscriptena (~1 GB SDK). Wystarczy sam **LLVM (`clang` + `lld` z `wasm-ld`)**:

```bash
# Ubuntu / Debian
sudo apt update && sudo apt install -y clang lld

# macOS (Homebrew)
brew install llvm
export PATH="$(brew --prefix llvm)/bin:$PATH"

# Windows (winget)
winget install LLVM.LLVM
```

Sprawdź, czy działa:

```bash
clang++ --version
wasm-ld --version
```

---

## 2. Krok 1 — Audyt oryginalnego kodu (co odcina nas od przeglądarki)

W `src/CShips.cpp` i `src/funkcje.cpp` są 4 rzeczy specyficzne dla Windowsa / terminala:

| Co było w oryginale (`src/`) | Dlaczego nie działa w przeglądarce | Czym to zastępujemy w Wasm |
|---|---|---|
| `<windows.h>`, `SetConsoleTextAttribute`, `system("cls")`, `cout` | Przeglądarka nie ma konsoli Win32 | Dwie tablice w pamięci Wasm: `screen_chars[27*64]` + `screen_attrs[27*64]` z tymi samymi kodami kolorów (`7`, `2`, `1`, `9`, `12`, `240`, `64`, `32`), które JS maluje na `<canvas>` |
| `<conio.h>`, `getch()`, `cin.get()`, `getline(cin, ...)` | Blokująca pętla `while` zamrozi główny wątek UI w przeglądarce | Jawna **maszyna stanów** (`enum GameState`) + funkcja `handle_key(key, ch)` wywoływana przez JS na zdarzeniu `keydown` |
| `<fstream>` (`cships.csh`, `hsc.csh`) | Brak dostępu do lokalnego systemu plików | Dwa callbacki importowane z JS (`js_save_storage`, `js_load_storage`) podpięte pod `localStorage` |
| `srand(time(NULL))` + `rand()` | Brak `<ctime>` w trybie `-nostdlib` (i był tam bug!) | Prosty generator `xorshift32` zasiewany **raz** w `init(seed)` z `Date.now()` / `Math.random()` z JS |

---

## 3. Krok 2 — Naprawa bugów pamięci i wydajności (zanim skompilujesz)

Przy ręcznym przepisywaniu do nowego pliku (np. `wasm/cships_wasm.cpp` — nie edytuj `src/`!) popraw od razu te 6 miejsc:

### 3.1. Przepełnienie bufora przy zerowaniu `lokal` (`src/CShips.cpp:21-31`)
Oryginał ma `int lokal[2][6][3][3][2]`, ale pętla szła `b < 7` (nadpisując pamięć za tablicą!) i `e < 1` (zostawiając indeks `1` niezainicjalizowany):
```cpp
// ZAMIAST 5 zagnieżdżonych pętli z błędnym zakresem:
memset(lokal, 0, sizeof(lokal));
```

### 3.2. Odczyt poza tablicą w `rozstawCOM()` (`src/funkcje.cpp:81`)
Przy `a == 8` wyrażenie `t[a+2][b]` czytało `t[10][b]`:
```cpp
// Statek 2 zajmuje tylko (a, b) i (a+1, b):
if (a < 9 && t[a][b] == 0 && t[a + 1][b] == 0) { ... }
```

### 3.3. Ujemne indeksy w `rozstawP()` (`src/funkcje.cpp:236-271, 312-322`)
Gdy przechodziłeś ze statku 1 na statek 2/3/4/5 przy krawędzi planszy (`pozycja[0] == 0` lub `pozycja[1] == 0`), kod rysujący od razu czytał `p[-1][j]` / `p[i][-2]`, bo clampowanie było dopiero po `getch()`.
```cpp
// Wywołuj PRZED rysowaniem i NATYCHMIAST po zmianie typu statku:
void clamp_placement_cursor() {
    if (statek == 2 && pozycja[0] < 1) pozycja[0] = 9;
    if (statek == 3 && pozycja[0] < 2) pozycja[0] = 9;
    if (statek == 4 && pozycja[1] < 1) pozycja[1] = 9;
    if (statek == 5 && pozycja[1] < 2) pozycja[1] = 9;
}
```

### 3.4. Freeze bota pod koniec gry (`src/funkcje.cpp:61, 562-586`)
To był słynny bug z zawieszaniem się bota, gdy kończyły się wolne pola:
1. `srand(time(NULL))` było **wewnątrz `for(;;)`** — każde trafienie w już ostrzelane pole resetowało RNG na tę samą sekundę i losowało **w kółko te same współrzędne miliony razy na sekundę**, aż zegar przeskoczył o +1 s.
2. Warunek `if (plan[0][a][b] == 1) continue;` pomijał tylko pudła, ale nie trafienia (`== 2`), więc bot strzelał wielokrotnie w już trafione pola.

**Prosta naprawa O(100) — zero pętli powtórzeń, gwarantowany czas nawet przy 1 lub 0 wolnych polach:**
```cpp
void shotCOM() {
    int free_cells[100];
    int free_count = 0;
    for (int i = 0; i < 10; ++i)
        for (int j = 0; j < 10; ++j)
            if (plan[0][i][j] == 0)
                free_cells[free_count++] = i * 10 + j;

    if (free_count == 0) return;
    int pick = free_cells[rng_mod(free_count)];
    int a = pick / 10, b = pick % 10;
    // ... reszta strzału bota
}
```

### 3.5. Sortowanie High Scores (`src/funkcje.cpp:671-710`)
`wyniki()` sortowało tablicę `WYNIK`, ale nie przesuwało imion w `GRACZ`. Zamiast dwóch osobnych tablic użyj tablicy struktur:
```cpp
struct HighScoreEntry { char name[16]; int score; };
```
i sortuj całe struktury razem.

### 3.6. Reset punktów (`src/CShips.cpp:15`)
Przy nowej grze zawsze ustawiaj `points = 200;` (w oryginale zostawał wynik z poprzedniej partii).

---

## 4. Krok 3 — Przerobienie blokujących pętli na maszynę stanów

Zamiast `main()` z `do { ... pick = getch(); } while (pick != 13);`, zdefiniuj każdy ekran gry jako stan:

```cpp
enum GameState : int {
    STATE_MENU = 0,        // główne menu (NOWA GRA / KONTYNUUJ / WYNIKI / WYJSCIE)
    STATE_PLACE = 1,       // rozstawianie statków (dawne rozstawP)
    STATE_PLAY = 2,        // celowanie na radarze (dawne shotP)
    STATE_TURN_RESULT = 3, // pauza po strzale gracza i bota (dawne cin.get())
    STATE_CONFIRM_QUIT = 4,// "Czy na pewno chcesz opuscic gre?"
    STATE_CONFIRM_SAVE = 5,// "Czy chcesz zapisac swoja gre?"
    STATE_CONSOLE = 6,     // konsola po klawiszu ` (/cheat, /win, /lose, /hscr)
    STATE_GAME_OVER = 7,   // wygrana/przegrana + wpisywanie imienia
    STATE_HIGHSCORES = 8,  // tabela wyników (dawne wyniki)
    STATE_MESSAGE = 9,     // krótkie komunikaty ("Zapis pomyslny!", "Brak zapisanej gry!")
    STATE_EXITED = 10      // ekran po wybraniu WYJSCIE
};
```

Przepływ każdego ruchu z perspektywy przeglądarki:
1. Przeglądarka łapie `keydown` (lub `click`) → wywołuje `wasm.handle_key(keyCode, charCode)`.
2. C++ robi `switch (state)` → aktualizuje stan i wywołuje `render()`, które wypełnia bufor ekranu.
3. Funkcja natychmiast wraca do JS → JS rysuje bufor na `<canvas>`.

---

## 5. Krok 4 — Wirtualny ekran konsoli i eksporty Wasm

### 5.1. Minimum runtime dla `-nostdlib`
Gdy kompilujesz z `-nostdlib -Oz`, Clang potrafi zamienić pętle zerujące na wywołania `memset`/`memcpy`. Dopisz te 2 krótkie funkcje na górze pliku:

```cpp
extern "C" {
void* memset(void* dst, int val, unsigned long n) {
    uint8_t* p = static_cast<uint8_t*>(dst);
    for (unsigned long i = 0; i < n; ++i) p[i] = static_cast<uint8_t>(val);
    return dst;
}
void* memcpy(void* dst, const void* src, unsigned long n) {
    uint8_t* d = static_cast<uint8_t*>(dst);
    const uint8_t* s = static_cast<const uint8_t*>(src);
    for (unsigned long i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}
}
```

### 5.2. Bufor ekranu (64 kolumny × 27 wierszy)
```cpp
constexpr int SCREEN_COLS = 64;
constexpr int SCREEN_ROWS = 27;
uint8_t screen_chars[SCREEN_ROWS * SCREEN_COLS];
uint8_t screen_attrs[SCREEN_ROWS * SCREEN_COLS];
```
Zamiast `cout << "~ ";` piszesz pomocniczą funkcję `print("~ ")`, która wpisuje znaki do `screen_chars` i aktualny kolor (`cur_attr`) do `screen_attrs`.

### 5.3. Eksport funkcji dla JavaScriptu
Makro `WASM_EXPORT` gwarantuje brak manglowania nazw C++ (`extern "C"`) i widoczność symbolu dla linkera:

```cpp
#define WASM_EXPORT extern "C" __attribute__((visibility("default")))

WASM_EXPORT void init(uint32_t seed);
WASM_EXPORT void handle_key(int key_code, int char_code);
WASM_EXPORT void handle_cell_hover(int row, int col);
WASM_EXPORT void handle_cell_click(int row, int col);
WASM_EXPORT int get_screen_cols();
WASM_EXPORT int get_screen_rows();
WASM_EXPORT const uint8_t* get_screen_chars_ptr();
WASM_EXPORT const uint8_t* get_screen_attrs_ptr();
WASM_EXPORT int get_state();
WASM_EXPORT int get_points();
WASM_EXPORT int get_cheats();
```

---

## 6. Krok 5 — Importy JS dla zapisu gry (`cships.csh`) i wyników (`hsc.csh`)

W C++ deklarujesz dwie funkcje dostarczane przez przeglądarkę:

```cpp
extern "C" {
__attribute__((import_module("env"), import_name("js_save_storage")))
extern void js_save_storage(int slot, const char* ptr, int len);

__attribute__((import_module("env"), import_name("js_load_storage")))
extern int js_load_storage(int slot, char* ptr, int max_len);
}
```

- `slot = 0` → `cships.csh` (zapis stanu gry w tym samym formacie liczb oddzielonych spacjami)
- `slot = 1` → `hsc.csh` (wiersze `IMIE\tWYNIK\n`)

W C++ serializujesz liczby/tekst do statycznego bufora `char io_buf[4096]` i wywołujesz `js_save_storage(0, io_buf, len)`. Przy odczycie wywołujesz `int n = js_load_storage(0, io_buf, sizeof(io_buf) - 1)` i parsujesz liczby z walidacją zakresów (`0..9`), żeby uszkodzony `localStorage` nie wywalił gry.

---

## 7. Krok 6 — Kompilacja C++ → `.wasm`

Uruchom jedną komendę (dokładnie to robi [`wasm/build.sh`](wasm/build.sh)):

```bash
mkdir -p web
clang++ \
  --target=wasm32 \
  -std=c++17 \
  -Oz \
  -ffunction-sections \
  -fdata-sections \
  -Wall -Wextra -Werror \
  -nostdlib \
  -fno-exceptions \
  -fno-rtti \
  -Wl,--no-entry \
  -Wl,--export-dynamic \
  -Wl,--gc-sections \
  -Wl,--strip-all \
  -o web/cships.wasm \
  wasm/cships_wasm.cpp
```

### Co robi każda flaga?
- `--target=wasm32` — celuje w 32-bitowe WebAssembly zamiast x86/ARM.
- `-Oz` — maksymalna optymalizacja rozmiaru (z ~38 KB robi ~16 KB).
- `-nostdlib -fno-exceptions -fno-rtti` — odcina ciężką bibliotekę standardową C++ i mechanizmy wyjątków/RTTI.
- `-Wl,--no-entry` — moduł biblioteczny (nie ma funkcji `main()`, JS sam wywołuje `init()`).
- `-Wl,--export-dynamic` — eksportuje wszystko oznaczone `WASM_EXPORT`.
- `-Wl,--gc-sections -Wl,--strip-all` — wyrzuca nieużywany kod i symbole debugowe.

Sprawdź rozmiar:

```bash
ls -lh web/cships.wasm
gzip -c web/cships.wasm | wc -c   # ~6.5 KB!
```

---

## 8. Krok 7 — Podpięcie w JavaScript (minimalny host)

Tak wygląda serce integracji w JS (pełna wersja jako Web Component jest w [`web/cships-terminal.js`](web/cships-terminal.js)):

```js
let memory;
const encoder = new TextEncoder();
const decoder = new TextDecoder();
const KEYS = ["cships:cships.csh", "cships:hsc.csh"];

const imports = {
  env: {
    js_save_storage(slot, ptr, len) {
      const bytes = new Uint8Array(memory.buffer, ptr, len);
      localStorage.setItem(KEYS[slot], decoder.decode(bytes));
    },
    js_load_storage(slot, ptr, maxLen) {
      const str = localStorage.getItem(KEYS[slot]) || "";
      const encoded = encoder.encode(str);
      const n = Math.min(encoded.length, maxLen);
      new Uint8Array(memory.buffer, ptr, n).set(encoded.subarray(0, n));
      return n;
    },
  },
};

// 1. Załaduj i uruchom .wasm
const { instance } = await WebAssembly.instantiateStreaming(
  fetch("./cships.wasm"),
  imports
);
const api = instance.exports;
memory = api.memory;

// 2. Zainicjalizuj grę z entropią z przeglądarki
api.init((Date.now() ^ (Math.random() * 0xffffffff)) >>> 0);

// 3. Odczytaj bufor ekranu bez kopiowania (zero-copy view)
function paint(ctx) {
  const cols = api.get_screen_cols();
  const rows = api.get_screen_rows();
  const chars = new Uint8Array(memory.buffer, api.get_screen_chars_ptr(), cols * rows);
  const attrs = new Uint8Array(memory.buffer, api.get_screen_attrs_ptr(), cols * rows);
  // Narysuj każdą komórkę (r, c):
  // fg = attrs[i] & 0x0f, bg = (attrs[i] >> 4) & 0x0f, znak = String.fromCharCode(chars[i])
}

// 4. Przekazuj klawisze z przeglądarki do C++
window.addEventListener("keydown", (e) => {
  const map = { ArrowUp: 72, ArrowDown: 80, ArrowLeft: 75, ArrowRight: 77, Enter: 13, Escape: 27, Backspace: 8 };
  if (map[e.key]) {
    api.handle_key(map[e.key], 0);
  } else if (e.key.length === 1) {
    api.handle_key(0, e.key.charCodeAt(0));
  }
  paint(ctx);
});
```

---

## 9. Krok 8 — Testowanie (Node.js + przeglądarka)

### A. Szybki test samego `.wasm` w Node.js (bez przeglądarki)
Node.js obsługuje `WebAssembly.instantiate` natywnie — idealne do automatycznego testu logiki po każdej zmianie w C++:

```bash
node -e '
const fs = require("fs");
const wasm = fs.readFileSync("web/cships.wasm");
WebAssembly.instantiate(wasm, {
  env: { js_save_storage() {}, js_load_storage() { return 0; } }
}).then(({ instance }) => {
  const api = instance.exports;
  api.init(42);
  const cols = api.get_screen_cols();
  const buf = new Uint8Array(api.memory.buffer, api.get_screen_chars_ptr(), cols * 6);
  console.log(new TextDecoder().decode(buf).replace(new RegExp(`.{${cols}}`, "g"), "$&\n"));
});
'
```
Powinieneś zobaczyć w terminalu: `CSHIPS. WORIE PRODUCTIONS` i 4 pozycje menu!

### B. Uruchomienie w przeglądarce
Przeglądarka blokuje `fetch("./cships.wasm")` na protokole `file://`, więc zawsze testuj przez lokalny serwer HTTP:

```bash
python3 -m http.server 8080 --directory web
# albo:
npx serve web
```
Otwórz `http://localhost:8080`.

---

## 10. Krok 9 — Wrzucenie na własną stronę WWW

1. Skopiuj **2 pliki** na swój serwer / repo strony (np. do `/cships/`):
   - `web/cships.wasm`
   - `web/cships-terminal.js`
2. Wklej w dowolny HTML / Markdown / Astro / Next.js / WordPress:

```html
<script type="module" src="/cships/cships-terminal.js"></script>
<cships-game></cships-game>
```

### Checklista przed publikacją
- [ ] **MIME type:** Serwer najlepiej jak zwraca `Content-Type: application/wasm` dla plików `.wasm` (Cloudflare Pages, GitHub Pages, Netlify, Vercel, Nginx/Apache z nowszą konfiguracją robią to domyślnie). Jeśli stary hosting zwróci `application/octet-stream`, nasz `cships-terminal.js` i tak ma wbudowany fallback na `ArrayBuffer`.
- [ ] **Kompresja:** Gzip/Brotli na serwerze zmniejsza `cships.wasm` z 16 KB do ~6.5 KB.
- [ ] **Izolacja stylów:** `<cships-game>` używa Shadow DOM, więc CSS Twojej strony nie rozwali konsoli, a konsola nie zepsuje stylów strony.

---

## 11. Troubleshooting (Najczęstsze problemy przy ręcznym portowaniu)

| Problem | Przyczyna | Rozwiązanie |
|---|---|---|
| `wasm-ld: error: undefined symbol: memset` | Kompilacja z `-nostdlib` i optymalizacją `-O2`/`-Oz` wygenerowała wywołanie `memset` | Zdefiniuj własne `extern "C" void* memset(...)` i `memcpy(...)` (Krok 4.1) |
| `TypeError: WebAssembly: Response has unsupported MIME type` | Serwer nie wysyła `Content-Type: application/wasm` | Ustaw MIME na serwerze lub dodaj fallback `WebAssembly.instantiate(await res.arrayBuffer(), imports)` |
| `fetch()` rzuca błąd CORS przy otwieraniu `index.html` z dysku | Protokół `file://` blokuje `fetch` | Odpal przez lokalny serwer HTTP (`python3 -m http.server 8080 --directory web`) |
| `Uint8Array` nagle jest pusty / rzuca błąd | Jeśli pamięć Wasm urośnie (`memory.grow`), stary `memory.buffer` zostaje odłączony (*detached*) | Zawsze twórz widok `new Uint8Array(memory.buffer, ptr, len)` na bieżąco podczas rysowania zamiast cache'ować go na starcie |
| Strzałki przewijają stronę zamiast ruszać kursorem w grze | Brak `e.preventDefault()` na `ArrowUp/Down/Left/Right` | Dodaj `e.preventDefault()` w handlerze `keydown`, ale **tylko gdy komponent gry ma fokus** (żeby nie psuć scrollowania reszty strony) |
