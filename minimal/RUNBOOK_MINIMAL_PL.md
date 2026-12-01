# Minimalny Runbook WebAssembly (PL) — czysty vanilla HTML + JS + Clang

Materiał przygotowany z myślą o prostym, technicznym poradniku w stylu **koduje.pl**:
- **Zero dodatkowych technologii na froncie:** żadnego Shadow DOM, Web Components, Canvasa, Reacta, bundlerów ani nawet osobnego pliku `.js` — **jeden surowy [`index.html`](index.html)** ze zwykłym `<pre>`.
- **Zero magii Emscriptena:** kompilujemy C++ bezpośrednio przez `clang++ --target=wasm32`, żeby było widać goły mechanizm WebAssembly: `memory`, `exports` i `imports`.
- **Zero refaktoru i poprawiania starych bugów podczas portu:** skupiamy się wyłącznie na barierze **C++ ↔ WebAssembly ↔ przeglądarka**. Stare bugi z `src/` zostają nietknięte na osobny odcinek o debugowaniu.

Gotowe pliki w tym folderze:
```text
minimal/
  cships_min.cpp         ← najprostszy możliwy port C++ pod wasm32
  build.sh               ← jedna komenda kompilacji
  cships.wasm            ← wynik: 11,7 KB (4,6 KB po gzip!)
  index.html             ← ~115 linii surowego HTML + CSS + vanilla JS
  RUNBOOK_MINIMAL_PL.md  ← ten runbook
```

---

## 0. Rozgrzewka do pokazania na start (10-linijkowe „Hello Wasm”)

Zanim otworzysz CShips, najłatwiej wytłumaczyć WebAssembly w 2 minuty na funkcji `add(a, b)`:

```cpp
// add.cpp
extern "C" __attribute__((visibility("default")))
int add(int a, int b) {
    return a + b;
}
```

Kompilacja:
```bash
clang++ --target=wasm32 -nostdlib -Wl,--no-entry -Wl,--export-dynamic -o add.wasm add.cpp
```

Uruchomienie w surowym HTML:
```html
<script type="module">
  const { instance } = await WebAssembly.instantiateStreaming(fetch("./add.wasm"));
  console.log(instance.exports.add(2, 3)); // 5
</script>
```

**Jedno zdanie podsumowania dla widza:**
> Plik `.wasm` to w praktyce skompilowany moduł ES, który rozumie wyłącznie liczby (`i32`, `i64`, `f32`, `f64`) i ma jeden współdzielony `ArrayBuffer` (`memory.buffer`). Cała reszta to tylko konwencja, jak po tym buforze czytają się C++ i JavaScript.

---

## 1. Dlaczego czysty `clang++ --target=wasm32`, a nie Emscripten?

| Kryterium | Emscripten (`em++`) | Czysty `clang++ --target=wasm32` |
|---|---|---|
| Co generuje | `.wasm` + duży wygenerowany plik `.js` (często 50–300 KB glue code'u) | **Jeden goły plik `.wasm`** (u nas **11,7 KB**, po gzip **4,6 KB**) |
| Jak działa | Emuluje w przeglądarce mini-system operacyjny (POSIX, wirtualny dysk, strumienie) | Zero emulacji — sam piszesz 3 callbacki w JS i dokładnie wiesz, co leci między JS a Wasm |
| Wartość edukacyjna | Świetny do dużych portów (Doom, FFmpeg), ale ukrywa mechanikę Wasm | Idealny do nauki — widz widzi gołe `WebAssembly.instantiateStreaming`, `imports`, `exports` i `Uint8Array(memory.buffer)` |

---

## 2. Każda flaga kompilacji — techniczny powód (i co pęknie bez niej)

Pełna komenda z [`minimal/build.sh`](build.sh):

```bash
clang++ \
  --target=wasm32 \
  -std=c++17 \
  -Oz \
  -nostdlib \
  -fno-exceptions \
  -fno-rtti \
  -Wl,--no-entry \
  -Wl,--export-dynamic \
  -Wl,--strip-all \
  -o minimal/cships.wasm \
  minimal/cships_min.cpp
```

Poniżej rozbiórka **każdej flagi** — możesz je na nagraniu po kolei wyłączać i pokazywać na żywo dokładnie te błędy:

### 1) `--target=wasm32`
- **Techniczny powód:** Domyślnie `clang++` kompiluje kod pod architekturę CPU Twojego komputera (`x86_64` lub `arm64`) i format binarki Twojego OS-a (ELF na Linuxie, Mach-O na macOS, PE/EXE na Windowsie). Flaga `--target=wasm32` przełącza backend LLVM na 32-bitowy zestaw instrukcji WebAssembly (32-bitowe wskaźniki w pamięci liniowej do 4 GB) i wywołuje linker `wasm-ld`.
- **Bez tej flagi:** Dostaniesz zwykły plik wykonywalny na swój komputer, którego przeglądarka nie potrafi uruchomić.

### 2) `-nostdlib`
- **Techniczny powód:** Gdy kompilujesz zwykły program C++, kompilator automatycznie dolinkowuje kod startowy systemu operacyjnego (`crt1.o`), bibliotekę C (`libc`) i bibliotekę C++ (`libc++`). Zwykła instalacja LLVM na komputerze **nie zawiera** tych bibliotek skompilowanych pod `wasm32` (bo Wasm nie ma systemu operacyjnego ani wywołań systemowych `syscall`!).
- **Co dokładnie wyskoczy bez `-nostdlib`:**
  ```text
  wasm-ld: error: cannot open crt1.o: No such file or directory
  wasm-ld: error: unable to find library -lc++
  wasm-ld: error: unable to find library -lc
  ```
- **Techniczna konsekwencja:** Nie mamy `std::cout`, `std::string`, `<fstream>` ani `rand()`. Co więcej, Clang przy optymalizacji `-O2`/`-Oz` rozpoznaje pętle zerujące tablice i sam podmienia je na wywołania `memset()`/`memcpy()` — dlatego na górze [`cships_min.cpp`](cships_min.cpp) dopisujemy własne 4-linijkowe `extern "C" void* memset(...)` i `memcpy(...)`. (Fajny moment na nagraniu: zakomentuj `memset`, skompiluj i pokaż `undefined symbol: memset`!)

### 3) `-fno-exceptions -fno-rtti`
- **Techniczny powód:** Wyjątki C++ (`try`/`catch`/`throw`) oraz RTTI (`dynamic_cast`, `typeid`) wymagają po stronie runtime'u biblioteki `libc++abi` (funkcji typu `__cxa_throw`, tablic metadanych typów). Ponieważ użyliśmy `-nostdlib`, tej biblioteki nie ma.
- **Dlaczego je dodajemy:** Wyłączają generowanie tablic wyjątków i metadanych typów — plik jest mniejszy, a linker nie szuka brakujących symboli z `libc++abi`.

### 4) `-Wl,--no-entry`
- **Techniczny powód:** Prefiks `-Wl,` przekazuje flagę nie do kompilatora, tylko dalej do linkera (`wasm-ld`). Linker domyślnie zakłada, że budujesz **program konsolowy** z punktem wejścia `_start` (który uruchamia `main()` i kończy program). W przeglądarce budujemy **bibliotekę reaktywną** — nie ma jednego przebiegu `main()`, bo to JavaScript wywołuje `init()` i `handle_key()`.
- **Co dokładnie wyskoczy bez `-Wl,--no-entry`:**
  ```text
  wasm-ld: error: entry symbol not defined (pass --no-entry to suppress): _start
  ```

### 5) `-Wl,--export-dynamic` (+ `extern "C"` i `__attribute__((visibility("default")))`)
- **Techniczny powód:** Moduł Wasm z zasady izolacji **domyślnie nie wystawia na zewnątrz ŻADNEJ funkcji** — nawet jeśli napiszesz ją jako normalną globalną funkcję w C++.
- **Co się stanie bez `-Wl,--export-dynamic`:** Kompilacja **przejdzie bez błędu**, ale w JavaScript `instance.exports` będzie zawierać **tylko jedną rzecz**:
  ```js
  WebAssembly.Module.exports(module)
  // => [ { name: 'memory', kind: 'memory' } ]
  ```
  Żadnej funkcji `init`, żadnej `handle_key`!
- **Po co dwa atrybuty w makrze `WASM_EXPORT`?**
  ```cpp
  #define WASM_EXPORT extern "C" __attribute__((visibility("default")))
  ```
  - `extern "C"` — wyłącza **name mangling** C++ (C++ koduje typy argumentów w nazwie symbolu, np. `handle_key(int, int)` staje się `_Z10handle_keyii`, co byłoby koszmarem w JS). Z `extern "C"` symbol nazywa się czysto `handle_key`.
  - `__attribute__((visibility("default")))` — mówi linkerowi przy `--export-dynamic`, które dokładnie funkcje ma wystawić do `instance.exports` (alternatywą bez tego makra jest ręczne wypisywanie w komendzie `-Wl,--export=init -Wl,--export=handle_key ...`).

### 6) `-Oz`
- **Techniczny powód:** `-O0` (domyślne bez flagi optymalizacji) generuje masę nadmiarowych instrukcji ładowania/zapisu na stos lokalny. `-Oz` optymalizuje agresywnie pod **minimalny rozmiar bajtkodu** (czyli mniejszy plik do pobrania przez sieć).
- **Realna różnica na naszym `cships_min.cpp`:**
  - z `-O0`: **46 405 B** (~46 KB)
  - z `-Oz`: **11 741 B** (~11,7 KB, po gzip **4,6 KB** — 4× mniej!)

### 7) `-Wl,--strip-all`
- **Techniczny powód:** Usuwa z pliku `.wasm` opcjonalną sekcję `name` z wewnętrznymi nazwami funkcji i symboli debugowych (nie wpływa na eksporty).
- **Realna różnica:** `12 442 B` → `11 741 B`. (Wskazówka na nagranie: podczas debugowania w Chrome DevTools można tę flagę tymczasowo pominąć, bo DevTools pokażą wtedy czytelne nazwy funkcji C++ w stack trace!).

---

## 3. Cztery techniczne bariery w kodzie (i dlaczego robimy je właśnie tak)

Kiedy bierzesz oryginalne `src/CShips.cpp` + `src/funkcje.cpp` i przenosisz do przeglądarki, napotykasz dokładnie **4 twarde problemy architektoniczne**. Każdy z nich wynika z tego, jak działa przeglądarka:

### Bariera 1: `getch()` i pętle `while` vs jeden wątek przeglądarki
- **Oryginał:** `CShips.exe` wisi w `do { ... pick = getch(); } while (pick != 13);` — system operacyjny usypia proces, aż użytkownik naciśnie klawisz.
- **Techniczny powód, czemu to nie przejdzie w przeglądarce:** WebAssembly działa na **tym samym głównym wątku (main thread)** co Event Loop JavaScriptu i renderowanie strony. Nieskończona pętla czekająca na klawisz w C++ zablokowałaby zdarzenia `keydown` (przeglądarka nigdy nie mogłaby dostarczyć klawisza!) i zawiesiła kartę.
- **Rozwiązanie:** Odwracamy kontrolę (Inversion of Control). Zamiast „C++ pyta o klawisz”, to **JS nasłuchuje `keydown` i wywołuje `wasm.handle_key(code, ch)`**, a C++ pamięta aktualny ekran w prostym `enum State { ST_MENU, ST_PLACE, ST_PLAY, ... }` i natychmiast wraca do JS.
- *(Ciekawostka do wspomnienia na wideo: da się zachować blokujące `getch()`, przenosząc Wasm do Web Workera z `SharedArrayBuffer` + `Atomics.wait()`, albo używając Emscripten Asyncify — ale to ogromny narzut koncepcyjny. Maszyna stanów to najczystszy, natywny sposób dla weba.)*

### Bariera 2: Brak `<windows.h>` i `std::cout` → współdzielony bufor ekranu w `memory.buffer`
- **Oryginał:** `cout << "~ ";` + `SetConsoleTextAttribute(..., 240);` rysują bezpośrednio do bufora konsoli Windowsa.
- **Techniczny powód:** Wasm nie może dotykać DOM. Nie możemy też łatwo zwrócić z C++ obiektu JS ani tablicy stringów, bo ABI Wasm zna tylko liczby.
- **Rozwiązanie:** W C++ deklarujemy dwie zwykłe tablice bajtów:
  ```cpp
  uint8_t screen_chars[27 * 64]; // znaki ASCII
  uint8_t screen_attrs[27 * 64]; // oryginalne kody kolorów Win32: 7, 2, 1, 9, 12, 240, 64, 32
  ```
  C++ eksportuje ich **adresy** (`get_chars_ptr()`, `get_attrs_ptr()`), czyli zwykłe liczby całkowite będące offsetem w `memory.buffer`.
  JS otwiera na tej samej pamięci widok **bez kopiowania**:
  ```js
  const chars = new Uint8Array(memory.buffer, wasm.get_chars_ptr(), cols * rows);
  const attrs = new Uint8Array(memory.buffer, wasm.get_attrs_ptr(), cols * rows);
  ```
  I wrzuca tekst do zwykłego `<pre id="screen">` z klasami CSS `.a7`, `.a2`, `.a240` itd.
- **Dlaczego `<pre>` zamiast `<canvas>`?** Bo w poradniku o WebAssembly nie ma sensu tracić czasu na `devicePixelRatio`, `fillRect` i font metrics Canvasa. `<pre>` + `<span>` z klasą koloru to ~15 linijek banalnego JS, które każdy web dev rozumie w sekundę.
- **Ważny detal techniczny o `memory.buffer`:** Zawsze twórz `new Uint8Array(memory.buffer, ...)` wewnątrz funkcji `draw()`, a nie raz na początku skryptu — bo gdyby pamięć Wasm kiedykolwiek urosła (`memory.grow`), stary `ArrayBuffer` staje się *detached* (unieważniony).

### Bariera 3: Jak C++ woła funkcje z JS (`imports.env`)
- **Oryginał:** `rand()` (z `<cstdlib>`) oraz `fstream` (`cships.csh` / `hsc.csh`).
- **Techniczny powód:** W trybie `-nostdlib` nie ma `rand()` ani dysku, a przeglądarka i tak daje nam `Math.random()` i `localStorage` za darmo w JS.
- **Rozwiązanie:** W C++ deklarujemy funkcję bez ciała z atrybutem importu:
  ```cpp
  __attribute__((import_module("env"), import_name("js_rand")))
  extern int js_rand();
  ```
  Linker `wasm-ld` zapisuje ją w sekcji **Import** pliku `.wasm` zamiast rzucać błąd brakującego symbolu. A po stronie JS przekazujemy implementację przy ładowaniu:
  ```js
  const imports = {
    env: {
      js_rand: () => Math.floor(Math.random() * 0x7fffffff),
      js_save: (slot, ptr, len) => { /* TextDecoder + localStorage.setItem */ },
      js_load: (slot, ptr, maxLen) => { /* localStorage.getItem + TextEncoder */ },
    }
  };
  ```
- **Jak działa przekazywanie tekstu z C++ do JS (`js_save`) i z JS do C++ (`js_load`)?**
  - **C++ → JS:** C++ wpisuje bajty do swojego bufora `io_buf` i podaje JS dwie liczby: `(ptr, len)`. JS robi `new Uint8Array(memory.buffer, ptr, len)` + `TextDecoder.decode()`.
  - **JS → C++:** C++ rezerwuje `io_buf` i podaje JS `(ptr, maxLen)`. JS koduje string przez `TextEncoder.encode()`, kopiuje bajty metodą `.set()` w `memory.buffer` pod adres `ptr` i zwraca liczbę wpisanych bajtów.

### Bariera 4: Dlaczego `WebAssembly.instantiateStreaming(fetch(...))` wymaga serwera HTTP?
- **Techniczny powód:**
  1. Przeglądarki ze względów bezpieczeństwa (CORS / polityka `file://`) blokują `fetch("./cships.wasm")` z dysku.
  2. `instantiateStreaming` kompiluje bajtkod Wasm **w locie, jeszcze podczas pobierania sieciowego** (streaming compilation) — ale specyfikacja wymaga, aby serwer zwrócił nagłówek `Content-Type: application/wasm` (inaczej przeglądarka odrzuci strumień; wtedy trzeba użyć dwukrokowego `res.arrayBuffer()` → `WebAssembly.instantiate(buf, imports)`).

---

## 4. Kolejność live-codingu na nagranie (checklista krok po kroku)

1. **Pokazanie problemu (2 min):** Otwórz oryginalny `src/CShips.cpp` i `src/funkcje.cpp` — pokaż 4 rzeczy, których przeglądarka nie ma (`<windows.h>`, `getch()`, `<fstream>`, `rand()`).
2. **Rozgrzewka `add.cpp` → `add.wasm` (3 min):** Skompiluj jedną funkcję, pokaż na żywo błędy bez `-nostdlib`, bez `--no-entry` i pusty `exports` bez `--export-dynamic`.
3. **Wirtualny ekran w C++ (4 min):** Pokaż `screen_chars[]` i `screen_attrs[]` + `get_chars_ptr()` — wyjaśnij, że wskaźnik z C++ to w JS zwykły indeks w `Uint8Array(memory.buffer)`.
4. **Maszyna stanów + importy `js_rand` / `js_save` / `js_load` (5 min):** Pokaż `enum State`, `init()`, `handle_key()` oraz jak `imports.env` podłącza `Math.random()` i `localStorage`.
5. **Kompilacja `./minimal/build.sh` (2 min):** Zbuduj `minimal/cships.wasm`, porównaj `-O0` (46 KB) vs `-Oz` (11,7 KB / 4,6 KB gzip) vs oryginalne `CShips.exe` (42 KB!).
6. **Surowy [`minimal/index.html`](index.html) (5 min):** Zaledwie ~60 linii vanilla JS — `imports`, `instantiateStreaming`, pętla `draw()` do `<pre>`, `keydown` → `wasm.handle_key()`.
7. **Odpalenie lokalnie (1 min):**
   ```bash
   python3 -m http.server 8080 --directory minimal
   ```
   Otwórz `http://localhost:8080` — działa menu, rozstawianie statków, strzelanie, zapis `Esc`, konsola `` ` `` (`/cheat`, `/win`, `/lose`, `/hscr`) i wyniki!

---

## 5. Notatka o bugach z oryginału (materiał na osobny odcinek!)

Podczas tego minimalnego portu celowo **nie refaktorowaliśmy starej logiki gry** (np. `shotCOM()` nadal ma pętlę `for (;;)` z `if (plan[0][a][b] == 1) continue;` bez pomijania trafień `== 2`, `wyniki()` nie sortuje nazw z wynikami, a w oryginale `src/` były też wyjścia poza zakres tablic w `lokal`, `rozstawCOM` i `rozstawP`).

Kiedy będziesz chciał nagrać drugą część („Debugujemy i naprawiamy stare bugi C++ w WebAssembly”), gotową poprawioną wersję dla porównania masz obok w [`../wasm/cships_wasm.cpp`](../wasm/cships_wasm.cpp) oraz rozpisaną tabelkę bugów w [`../WASM_PORT_GUIDE.md`](../WASM_PORT_GUIDE.md).
