// CShips — WebAssembly Port (C++ -> wasm32)
// Original game by Worie (src/CShips.cpp & src/funkcje.cpp)
//
// Why this port is structured as an event-driven state machine:
//   The original Windows console app blocked inside getch() / cin.get() / getline()
//   loops. In a browser, JavaScript and WebAssembly share the UI thread, so blocking
//   loops would freeze the page. Instead, JS forwards each keyboard/pointer event
//   to handle_key() / handle_cell_click(), and C++ updates a 64x27 virtual console
//   buffer in Wasm linear memory that JS renders to the page.
//
// Key memory & performance bugs fixed from the original source:
//   1. CShips.cpp:22  — Out-of-bounds write: `b < 7` overflowed `lokal[2][6][3][3][2]`
//                        and `e < 1` left `lokal[...][1]` uninitialized.
//   2. funkcje.cpp:81 — Out-of-bounds read: `t[a+2][b]` accessed `t[10][b]` when `a == 8`.
//   3. funkcje.cpp:236-271, 312-322 — Negative-index OOB reads/writes (`p[-1][j]`,
//                        `p[i][-2]`) when transitioning ship types near board edges.
//   4. funkcje.cpp:61, 566 — `srand(time(NULL))` inside loops caused a 100% CPU
//                        1-second busy-wait freeze whenever the AI picked an already-
//                        targeted cell, and reused identical RNG sequences per ship type.
//   5. funkcje.cpp:568 — AI only skipped misses (`plan[0][a][b] == 1`) and kept shooting
//                        already-hit cells (`== 2`), deducting -3 points repeatedly.
//   6. funkcje.cpp:671-710 — High score sort moved scores without moving player names.
//   7. CShips.cpp:15  — `points` was not reset to 200 on new games; unused globals removed.

#include <stdint.h>

// ---------------------------------------------------------------------------
// Freestanding runtime helpers (zero stdlib/Emscripten bloat -> ~10 KB .wasm)
// ---------------------------------------------------------------------------
extern "C" {

void* memset(void* dst, int val, unsigned long n) {
    uint8_t* p = static_cast<uint8_t*>(dst);
    for (unsigned long i = 0; i < n; ++i) {
        p[i] = static_cast<uint8_t>(val);
    }
    return dst;
}

void* memcpy(void* dst, const void* src, unsigned long n) {
    uint8_t* d = static_cast<uint8_t*>(dst);
    const uint8_t* s = static_cast<const uint8_t*>(src);
    for (unsigned long i = 0; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

// ---------------------------------------------------------------------------
// Host functions imported from JavaScript (browser localStorage persistence)
//   slot 0 = "cships.csh" (saved game)
//   slot 1 = "hsc.csh"    (high scores)
// ---------------------------------------------------------------------------
__attribute__((import_module("env"), import_name("js_save_storage")))
extern void js_save_storage(int slot, const char* ptr, int len);

__attribute__((import_module("env"), import_name("js_load_storage")))
extern int js_load_storage(int slot, char* ptr, int max_len);

} // extern "C"

#define WASM_EXPORT extern "C" __attribute__((visibility("default")))

namespace {

// ---------------------------------------------------------------------------
// Virtual Windows Console Screen Buffer (64 cols x 27 rows)
// Uses the exact Windows SetConsoleTextAttribute color codes from the original:
//   7   (0x07) = White / light gray on black   (white())
//   2   (0x02) = Green on black                (green())
//   1   (0x01) = Blue on black                 (blue())
//   9   (0x09) = Bright blue on black          (enemy miss 'X')
//   12  (0x0C) = Bright red on black           (red())
//   240 (0xF0) = Black on white                (cursor / selected menu item)
//   64  (0x40) = BACKGROUND_RED                (invalid placement / hit under cursor)
//   32  (0x20) = BACKGROUND_GREEN              (cheat highlight on enemy ship)
// ---------------------------------------------------------------------------
constexpr int SCREEN_COLS = 64;
constexpr int SCREEN_ROWS = 27;

constexpr uint8_t ATTR_WHITE     = 7;
constexpr uint8_t ATTR_GREEN     = 2;
constexpr uint8_t ATTR_BLUE      = 1;
constexpr uint8_t ATTR_BR_BLUE   = 9;
constexpr uint8_t ATTR_RED       = 12;
constexpr uint8_t ATTR_INVERTED  = 240;
constexpr uint8_t ATTR_BG_RED    = 64;
constexpr uint8_t ATTR_BG_GREEN  = 32;

uint8_t screen_chars[SCREEN_ROWS * SCREEN_COLS];
uint8_t screen_attrs[SCREEN_ROWS * SCREEN_COLS];
int cur_row = 0;
int cur_col = 0;
uint8_t cur_attr = ATTR_WHITE;

void cls() {
    for (int i = 0; i < SCREEN_ROWS * SCREEN_COLS; ++i) {
        screen_chars[i] = ' ';
        screen_attrs[i] = ATTR_WHITE;
    }
    cur_row = 0;
    cur_col = 0;
    cur_attr = ATTR_WHITE;
}

void set_attr(uint8_t attr) { cur_attr = attr; }
void white() { cur_attr = ATTR_WHITE; }
void green() { cur_attr = ATTR_GREEN; }
void blue()  { cur_attr = ATTR_BLUE; }
void red()   { cur_attr = ATTR_RED; }

void put_char(char ch) {
    if (ch == '\n') {
        cur_row++;
        cur_col = 0;
        return;
    }
    if (ch == '\t') {
        int next_tab = ((cur_col / 8) + 1) * 8;
        while (cur_col < next_tab && cur_col < SCREEN_COLS) {
            if (cur_row >= 0 && cur_row < SCREEN_ROWS) {
                int idx = cur_row * SCREEN_COLS + cur_col;
                screen_chars[idx] = ' ';
                screen_attrs[idx] = cur_attr;
            }
            cur_col++;
        }
        return;
    }
    if (cur_row >= 0 && cur_row < SCREEN_ROWS && cur_col >= 0 && cur_col < SCREEN_COLS) {
        int idx = cur_row * SCREEN_COLS + cur_col;
        screen_chars[idx] = static_cast<uint8_t>(ch);
        screen_attrs[idx] = cur_attr;
    }
    cur_col++;
}

void print(const char* s) {
    while (*s) {
        put_char(*s++);
    }
}

void print_int(int v) {
    char buf[16];
    int n = 0;
    unsigned int uv;
    if (v < 0) {
        put_char('-');
        uv = static_cast<unsigned int>(-(v + 1)) + 1u;
    } else {
        uv = static_cast<unsigned int>(v);
    }
    if (uv == 0) {
        put_char('0');
        return;
    }
    while (uv > 0) {
        buf[n++] = static_cast<char>('0' + (uv % 10u));
        uv /= 10u;
    }
    while (n > 0) {
        put_char(buf[--n]);
    }
}

// ---------------------------------------------------------------------------
// Deterministic xorshift32 PRNG — seeded ONCE in init(), never inside loops!
// ---------------------------------------------------------------------------
uint32_t rng_state = 0x12345678u;

void rng_seed(uint32_t s) {
    rng_state = (s == 0u) ? 0x9E3779B9u : s;
}

uint32_t rng_next() {
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

int rng_mod(int n) {
    return static_cast<int>(rng_next() % static_cast<uint32_t>(n));
}

// ---------------------------------------------------------------------------
// Key Codes (matching the original getch() values & standard ASCII)
// ---------------------------------------------------------------------------
constexpr int KEY_UP        = 72;   // GORA
constexpr int KEY_DOWN      = 80;   // DOL
constexpr int KEY_LEFT      = 75;   // LEWO
constexpr int KEY_RIGHT     = 77;   // PRAWO
constexpr int KEY_ENTER     = 13;
constexpr int KEY_ESC       = 27;
constexpr int KEY_BACKTICK  = 96;   // `
constexpr int KEY_BACKSPACE = 8;
constexpr int KEY_SPACE     = 32;

// ---------------------------------------------------------------------------
// Game State Machine
// ---------------------------------------------------------------------------
enum GameState : int {
    STATE_MENU         = 0,
    STATE_PLACE        = 1,
    STATE_PLAY         = 2,
    STATE_TURN_RESULT  = 3,
    STATE_CONFIRM_QUIT = 4,
    STATE_CONFIRM_SAVE = 5,
    STATE_CONSOLE      = 6,
    STATE_GAME_OVER    = 7,
    STATE_HIGHSCORES   = 8,
    STATE_MESSAGE      = 9,
    STATE_EXITED       = 10
};

// Storage slots
constexpr int SLOT_SAVE = 0; // cships.csh
constexpr int SLOT_HSC  = 1; // hsc.csh

// Core game tables (same names & layout as original funkcje.cpp!)
int t[10][10];              // Computer ships (0..5)
int p[10][10];              // Player ships (0..5)
int l[6];                   // Player placed ship counts per type (1..5)
int lCOM[6];                // Computer placed ship counts per type (1..5)
int lokal[2][6][3][3][2];   // Ship coordinates for hit/sink detection
int plan[2][10][10];        // plan[0] = COM shots on player, plan[1] = player shots on COM
int pozycja[2];             // Cursor [row, col]
int points = 200;
int cheats = 0;
int rezygnacja = 0;

// UI / State machine variables
GameState state = STATE_MENU;
GameState prev_state = STATE_MENU;
GameState next_state_after_msg = STATE_MENU;
int menu_choice = 0;
int confirm_choice = 0;
int statek = 1;             // Current ship type being placed (1..5)
int player_won = 0;

// Messages shown after a turn or notification
char msg_player[64];
uint8_t msg_player_attr = ATTR_WHITE;
char msg_com[80];
uint8_t msg_com_attr = ATTR_WHITE;
char msg_notice[64];

// Text input buffer (for cheat console & high-score player name)
char input_buf[32];
int input_len = 0;

// I/O serialization scratch buffer
char io_buf[4096];

// High scores table (up to 64 stored entries, Top 10 displayed)
struct HighScoreEntry {
    char name[16];
    int score;
};
constexpr int MAX_HSC = 64;
HighScoreEntry hsc_entries[MAX_HSC];
int hsc_count = 0;

// Small string helpers
void str_copy(char* dst, const char* src, int max_len) {
    int i = 0;
    while (src[i] && i < max_len - 1) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

bool str_eq(const char* a, const char* b) {
    while (*a && *b) {
        if (*a != *b) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

// ---------------------------------------------------------------------------
// Text Serialization Helpers (100% compatible with original cships.csh & hsc.csh)
// ---------------------------------------------------------------------------
struct BufWriter {
    char* buf;
    int pos;
    int cap;

    void put(char c) {
        if (pos < cap - 1) buf[pos++] = c;
    }
    void puts(const char* s) {
        while (*s) put(*s++);
    }
    void put_int(int v) {
        char tmp[16];
        int n = 0;
        unsigned int uv;
        if (v < 0) {
            put('-');
            uv = static_cast<unsigned int>(-(v + 1)) + 1u;
        } else {
            uv = static_cast<unsigned int>(v);
        }
        if (uv == 0) {
            put('0');
            return;
        }
        while (uv > 0) {
            tmp[n++] = static_cast<char>('0' + (uv % 10u));
            uv /= 10u;
        }
        while (n > 0) put(tmp[--n]);
    }
    void finish() { buf[pos] = '\0'; }
};

struct BufReader {
    const char* buf;
    int pos;
    int len;

    void skip_ws() {
        while (pos < len && (buf[pos] == ' ' || buf[pos] == '\t' || buf[pos] == '\r' || buf[pos] == '\n')) {
            pos++;
        }
    }

    bool read_int(int& out) {
        skip_ws();
        if (pos >= len) return false;
        bool neg = false;
        if (buf[pos] == '-') {
            neg = true;
            pos++;
        }
        if (pos >= len || buf[pos] < '0' || buf[pos] > '9') return false;
        int val = 0;
        while (pos < len && buf[pos] >= '0' && buf[pos] <= '9') {
            val = val * 10 + (buf[pos] - '0');
            pos++;
        }
        out = neg ? -val : val;
        return true;
    }

    bool read_word(char* out, int max_len) {
        skip_ws();
        if (pos >= len) return false;
        int n = 0;
        while (pos < len && buf[pos] != ' ' && buf[pos] != '\t' && buf[pos] != '\r' && buf[pos] != '\n') {
            if (n < max_len - 1) out[n++] = buf[pos];
            pos++;
        }
        out[n] = '\0';
        return n > 0;
    }
};

// ---------------------------------------------------------------------------
// Game Logic (ported directly from src/CShips.cpp & src/funkcje.cpp)
// ---------------------------------------------------------------------------
void reset_game_state() {
    rezygnacja = 0;
    points = 200;
    pozycja[0] = 0;
    pozycja[1] = 0;
    statek = 1;
    msg_player[0] = '\0';
    msg_com[0] = '\0';

    for (int i = 0; i < 6; ++i) {
        l[i] = 0;
        lCOM[i] = 0;
    }

    // FIX #1: Original loop used `b < 7` (buffer overflow!) and `e < 1` (uninitialized!).
    memset(lokal, 0, sizeof(lokal));
    memset(t, 0, sizeof(t));
    memset(p, 0, sizeof(p));
    memset(plan, 0, sizeof(plan));
}

void rozstawCOM() {
    // Retry guard ensures guaranteed termination even in worst-case RNG draws.
    for (int attempt = 0; attempt < 20; ++attempt) {
        memset(t, 0, sizeof(t));
        memset(lCOM, 0, sizeof(lCOM));
        memset(lokal[0], 0, sizeof(lokal[0]));
        bool ok = true;

        for (int s = 1; s < 6 && ok; ++s) {
            int tries = 0;
            // FIX #4: Never call srand(time(NULL)) inside the loop!
            switch (s) {
            case 1:
                while (lCOM[s] < 3) {
                    if (++tries > 1000) { ok = false; break; }
                    int a = rng_mod(10), b = rng_mod(10);
                    if (t[a][b] == 0) {
                        lokal[0][s][lCOM[s]][0][0] = a;
                        lokal[0][s][lCOM[s]][0][1] = b;
                        t[a][b] = 1;
                        lCOM[s]++;
                    }
                }
                break;
            case 2:
                while (lCOM[s] < 2) {
                    if (++tries > 1000) { ok = false; break; }
                    int a = rng_mod(10), b = rng_mod(10);
                    // FIX #2: Removed out-of-bounds `t[a+2][b] == 0` read when `a == 8`.
                    if (a < 9 && t[a][b] == 0 && t[a + 1][b] == 0) {
                        t[a][b] = 2;
                        t[a + 1][b] = 2;
                        lokal[0][s][lCOM[s]][0][0] = a;
                        lokal[0][s][lCOM[s]][0][1] = b;
                        lokal[0][s][lCOM[s]][1][0] = a + 1;
                        lokal[0][s][lCOM[s]][1][1] = b;
                        lCOM[s]++;
                    }
                }
                break;
            case 3:
                while (lCOM[s] < 1) {
                    if (++tries > 1000) { ok = false; break; }
                    int a = rng_mod(10), b = rng_mod(10);
                    if (a > 0 && a < 9 && t[a][b] == 0 && t[a + 1][b] == 0 && t[a - 1][b] == 0) {
                        t[a - 1][b] = 3;
                        t[a][b] = 3;
                        t[a + 1][b] = 3;
                        lokal[0][s][lCOM[s]][0][0] = a;
                        lokal[0][s][lCOM[s]][0][1] = b;
                        lokal[0][s][lCOM[s]][1][0] = a + 1;
                        lokal[0][s][lCOM[s]][1][1] = b;
                        lokal[0][s][lCOM[s]][2][0] = a - 1;
                        lokal[0][s][lCOM[s]][2][1] = b;
                        lCOM[s]++;
                    }
                }
                break;
            case 4:
                while (lCOM[s] < 2) {
                    if (++tries > 1000) { ok = false; break; }
                    int a = rng_mod(10), b = rng_mod(10);
                    if (b < 9 && t[a][b] == 0 && t[a][b + 1] == 0) {
                        lokal[0][s][lCOM[s]][0][0] = a;
                        lokal[0][s][lCOM[s]][0][1] = b;
                        lokal[0][s][lCOM[s]][1][0] = a;
                        lokal[0][s][lCOM[s]][1][1] = b + 1;
                        t[a][b] = 4;
                        t[a][b + 1] = 4;
                        lCOM[s]++;
                    }
                }
                break;
            case 5:
                while (lCOM[s] < 1) {
                    if (++tries > 1000) { ok = false; break; }
                    int a = rng_mod(10), b = rng_mod(10);
                    if (b > 0 && b < 9 && t[a][b] == 0 && t[a][b + 1] == 0 && t[a][b - 1] == 0) {
                        lokal[0][s][lCOM[s]][0][0] = a;
                        lokal[0][s][lCOM[s]][0][1] = b;
                        lokal[0][s][lCOM[s]][1][0] = a;
                        lokal[0][s][lCOM[s]][1][1] = b + 1;
                        lokal[0][s][lCOM[s]][2][0] = a;
                        lokal[0][s][lCOM[s]][2][1] = b - 1;
                        t[a][b - 1] = 5;
                        t[a][b] = 5;
                        t[a][b + 1] = 5;
                        lCOM[s]++;
                    }
                }
                break;
            }
        }
        if (ok) return;
    }
}

// FIX #3: Always keep placement cursor in safe bounds for the current ship size
// so `p[r-1][c]`, `p[r-2][c]`, `p[r][c-1]`, `p[r][c-2]` can NEVER underflow!
void clamp_placement_cursor() {
    if (pozycja[0] < 0) pozycja[0] = 0;
    if (pozycja[0] > 9) pozycja[0] = 9;
    if (pozycja[1] < 0) pozycja[1] = 0;
    if (pozycja[1] > 9) pozycja[1] = 9;

    if (statek == 2 && pozycja[0] < 1) pozycja[0] = 9;
    if (statek == 3 && pozycja[0] < 2) pozycja[0] = 9;
    if (statek == 4 && pozycja[1] < 1) pozycja[1] = 9;
    if (statek == 5 && pozycja[1] < 2) pozycja[1] = 9;
}

bool placement_overlaps(int r, int c, int ship) {
    if (ship == 1) return p[r][c] != 0;
    if (ship == 2) return (r < 1) || p[r][c] != 0 || p[r - 1][c] != 0;
    if (ship == 3) return (r < 2) || p[r][c] != 0 || p[r - 1][c] != 0 || p[r - 2][c] != 0;
    if (ship == 4) return (c < 1) || p[r][c] != 0 || p[r][c - 1] != 0;
    if (ship == 5) return (c < 2) || p[r][c] != 0 || p[r][c - 1] != 0 || p[r][c - 2] != 0;
    return true;
}

bool cell_in_ship_preview(int i, int j, int r, int c, int ship) {
    if (ship == 1) return i == r && j == c;
    if (ship == 2) return j == c && (i == r || i == r - 1);
    if (ship == 3) return j == c && (i == r || i == r - 1 || i == r - 2);
    if (ship == 4) return i == r && (j == c || j == c - 1);
    if (ship == 5) return i == r && (j == c || j == c - 1 || j == c - 2);
    return false;
}

// Save & Load in exact cships.csh format
void save_game_to_storage() {
    BufWriter w{io_buf, 0, static_cast<int>(sizeof(io_buf))};
    for (int i = 0; i < 10; ++i)
        for (int j = 0; j < 10; ++j) { w.put_int(p[i][j]); w.put(' '); }
    w.put('\n');
    for (int i = 0; i < 10; ++i)
        for (int j = 0; j < 10; ++j) { w.put_int(t[i][j]); w.put(' '); }
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 6; ++j)
            for (int h = 0; h < 3; ++h)
                for (int k = 0; k < 3; ++k)
                    for (int z = 0; z < 2; ++z) { w.put_int(lokal[i][j][h][k][z]); w.put(' '); }
    w.put('\n');
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 10; ++j)
            for (int h = 0; h < 10; ++h) { w.put_int(plan[i][j][h]); w.put(' '); }
    w.put('\n');
    w.put_int(pozycja[0]); w.put(' '); w.put_int(pozycja[1]); w.put('\n');
    w.put_int(points); w.put('\n');
    w.finish();

    js_save_storage(SLOT_SAVE, io_buf, w.pos);
}

bool load_game_from_storage() {
    int n = js_load_storage(SLOT_SAVE, io_buf, static_cast<int>(sizeof(io_buf)) - 1);
    if (n <= 0) return false;
    io_buf[n] = '\0';

    BufReader r{io_buf, 0, n};
    int tp[10][10], tt[10][10], tlokal[2][6][3][3][2], tplan[2][10][10];
    int tpos[2], tpts;

    for (int i = 0; i < 10; ++i)
        for (int j = 0; j < 10; ++j)
            if (!r.read_int(tp[i][j])) return false;
    for (int i = 0; i < 10; ++i)
        for (int j = 0; j < 10; ++j)
            if (!r.read_int(tt[i][j])) return false;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 6; ++j)
            for (int h = 0; h < 3; ++h)
                for (int k = 0; k < 3; ++k)
                    for (int z = 0; z < 2; ++z)
                        if (!r.read_int(tlokal[i][j][h][k][z])) return false;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 10; ++j)
            for (int h = 0; h < 10; ++h)
                if (!r.read_int(tplan[i][j][h])) return false;
    if (!r.read_int(tpos[0]) || !r.read_int(tpos[1]) || !r.read_int(tpts)) return false;

    // Validate bounds so malformed localStorage data can never cause OOB access.
    if (tpos[0] < 0 || tpos[0] > 9) tpos[0] = 0;
    if (tpos[1] < 0 || tpos[1] > 9) tpos[1] = 0;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 6; ++j)
            for (int h = 0; h < 3; ++h)
                for (int k = 0; k < 3; ++k)
                    for (int z = 0; z < 2; ++z)
                        if (tlokal[i][j][h][k][z] < 0 || tlokal[i][j][h][k][z] > 9)
                            tlokal[i][j][h][k][z] = 0;

    memcpy(p, tp, sizeof(p));
    memcpy(t, tt, sizeof(t));
    memcpy(lokal, tlokal, sizeof(lokal));
    memcpy(plan, tplan, sizeof(plan));
    pozycja[0] = tpos[0];
    pozycja[1] = tpos[1];
    points = tpts;
    rezygnacja = 0;
    msg_player[0] = '\0';
    msg_com[0] = '\0';
    return true;
}

// High scores load/save/sort (FIX #6: sort (name, score) pairs together!)
void load_highscores() {
    hsc_count = 0;
    int n = js_load_storage(SLOT_HSC, io_buf, static_cast<int>(sizeof(io_buf)) - 1);
    if (n <= 0) return;
    io_buf[n] = '\0';

    BufReader r{io_buf, 0, n};
    while (hsc_count < MAX_HSC) {
        char nm[16];
        int sc = 0;
        if (!r.read_word(nm, 16)) break;
        if (!r.read_int(sc)) break;
        str_copy(hsc_entries[hsc_count].name, nm, 16);
        hsc_entries[hsc_count].score = sc;
        hsc_count++;
    }

    // Insertion sort descending by score — keeps player names paired with their scores!
    for (int i = 1; i < hsc_count; ++i) {
        HighScoreEntry key = hsc_entries[i];
        int j = i - 1;
        while (j >= 0 && hsc_entries[j].score < key.score) {
            hsc_entries[j + 1] = hsc_entries[j];
            --j;
        }
        hsc_entries[j + 1] = key;
    }
}

void append_highscore(const char* player_name, int score) {
    load_highscores();
    if (hsc_count < MAX_HSC) {
        str_copy(hsc_entries[hsc_count].name, player_name, 16);
        hsc_entries[hsc_count].score = score;
        hsc_count++;
    } else if (score > hsc_entries[MAX_HSC - 1].score) {
        str_copy(hsc_entries[MAX_HSC - 1].name, player_name, 16);
        hsc_entries[MAX_HSC - 1].score = score;
    }

    // Sort and persist
    for (int i = 1; i < hsc_count; ++i) {
        HighScoreEntry key = hsc_entries[i];
        int j = i - 1;
        while (j >= 0 && hsc_entries[j].score < key.score) {
            hsc_entries[j + 1] = hsc_entries[j];
            --j;
        }
        hsc_entries[j + 1] = key;
    }

    BufWriter w{io_buf, 0, static_cast<int>(sizeof(io_buf))};
    for (int i = 0; i < hsc_count; ++i) {
        w.puts(hsc_entries[i].name);
        w.put('\t');
        w.put_int(hsc_entries[i].score);
        w.put('\n');
    }
    w.finish();
    js_save_storage(SLOT_HSC, io_buf, w.pos);
}

void clear_highscores() {
    hsc_count = 0;
    js_save_storage(SLOT_HSC, "", 0);
}

// Check if either fleet is wiped out
bool check_game_over() {
    int sumaP = 0, sumaCOM = 0;
    for (int i = 0; i < 10; ++i) {
        for (int j = 0; j < 10; ++j) {
            sumaCOM += t[i][j];
            sumaP += p[i][j];
        }
    }
    if (rezygnacja == 1) sumaP = 0;
    if (sumaCOM == 0 || sumaP == 0) {
        player_won = (sumaCOM == 0 && rezygnacja != 1) ? 1 : 0;
        input_len = 0;
        input_buf[0] = '\0';
        state = STATE_GAME_OVER;
        return true;
    }
    return false;
}

// Computer shot (FIX #4 & #5: no srand in loop, skip BOTH misses & hits, and
// collect remaining unshot cells in a single O(100) pass so late-game turns
// never stall or loop even when 1 or 0 cells remain!)
void shotCOM() {
    int free_cells[100];
    int free_count = 0;
    for (int i = 0; i < 10; ++i) {
        for (int j = 0; j < 10; ++j) {
            if (plan[0][i][j] == 0) {
                free_cells[free_count++] = i * 10 + j;
            }
        }
    }
    if (free_count == 0) {
        msg_com[0] = '\0';
        return;
    }
    int pick = free_cells[rng_mod(free_count)];
    int a = pick / 10;
    int b = pick % 10;

    char lit = static_cast<char>('A' + a);
    BufWriter w{msg_com, 0, static_cast<int>(sizeof(msg_com))};
    w.puts("Przeciwnik strzela w punkt ");
    w.put(lit);
    w.put(':');
    w.put_int(b);
    if (p[a][b] == 0) {
        w.puts(" i nie trafia w zaden obiekt!");
        plan[0][a][b] = 1;
        msg_com_attr = ATTR_WHITE;
    } else {
        w.puts(" i trafia!");
        p[a][b] = 0;
        points -= 3;
        plan[0][a][b] = 2;
        msg_com_attr = ATTR_RED;
    }
    w.finish();
}

// Player fires at (r, c)
void fire_player_shot(int r, int c) {
    if (plan[1][r][c] != 0) {
        str_copy(msg_player, "Juz tutaj strzelales!", sizeof(msg_player));
        msg_player_attr = ATTR_WHITE;
        msg_com[0] = '\0';
        return;
    }

    plan[1][r][c] = 1;
    int ship = t[r][c];
    if (ship != 0) {
        plan[1][r][c] = 2;
        msg_player_attr = ATTR_GREEN;

        if (ship == 1) {
            t[r][c] = 0;
            points += 1;
            str_copy(msg_player, "Ha! Trafiony zatopiony!", sizeof(msg_player));
        } else if (ship == 2 || ship == 4) {
            t[r][c] = 0;
            bool sunk = false;
            for (int i = 0; i < 2; ++i) {
                int r0 = lokal[0][ship][i][0][0], c0 = lokal[0][ship][i][0][1];
                int r1 = lokal[0][ship][i][1][0], c1 = lokal[0][ship][i][1][1];
                if ((r0 == r && c0 == c) || (r1 == r && c1 == c)) {
                    if (t[r0][c0] == 0 && t[r1][c1] == 0) {
                        sunk = true;
                        points += 2;
                    }
                    break;
                }
            }
            str_copy(msg_player, sunk ? "Ha! Trafiony zatopiony!" : "Trafiony!", sizeof(msg_player));
        } else if (ship == 3 || ship == 5) {
            t[r][c] = 0;
            int r0 = lokal[0][ship][0][0][0], c0 = lokal[0][ship][0][0][1];
            int r1 = lokal[0][ship][0][1][0], c1 = lokal[0][ship][0][1][1];
            int r2 = lokal[0][ship][0][2][0], c2 = lokal[0][ship][0][2][1];
            if (t[r0][c0] == 0 && t[r1][c1] == 0 && t[r2][c2] == 0) {
                points += 5;
                str_copy(msg_player, "Ha! Trafiony zatopiony!", sizeof(msg_player));
            } else {
                str_copy(msg_player, "Trafiony!", sizeof(msg_player));
            }
        }
    } else {
        points -= 1;
        msg_player_attr = ATTR_WHITE;
        str_copy(msg_player, "Pudlo!", sizeof(msg_player));
    }

    // Check if player just won before letting COM shoot
    int sumaCOM = 0;
    for (int i = 0; i < 10; ++i)
        for (int j = 0; j < 10; ++j)
            sumaCOM += t[i][j];

    if (sumaCOM > 0) {
        shotCOM();
    } else {
        msg_com[0] = '\0';
    }

    state = STATE_TURN_RESULT;
}

// ---------------------------------------------------------------------------
// Screen Rendering (writes directly into screen_chars[] & screen_attrs[])
// ---------------------------------------------------------------------------
void draw_player_board() {
    white();
    print("  0 1 2 3 4 5 6 7 8 9\n");
    for (int i = 0; i < 10; ++i) {
        white();
        put_char(static_cast<char>('A' + i));
        put_char(' ');
        for (int j = 0; j < 10; ++j) {
            if (plan[0][i][j] == 1) {
                set_attr(ATTR_BR_BLUE);
                print("X ");
                white();
                continue;
            }
            if (plan[0][i][j] == 2) {
                red();
                print("X ");
                white();
                continue;
            }
            if (p[i][j] == 0) {
                blue();
                print("~ ");
            } else {
                green();
                if (p[i][j] == 1) print("& ");
                else if (p[i][j] == 2) print("v ");
                else if (p[i][j] == 3) print("V ");
                else if (p[i][j] == 4) print("< ");
                else if (p[i][j] == 5) print("> ");
            }
            white();
        }
        put_char('\n');
    }
}

void draw_enemy_radar() {
    white();
    print("  0 1 2 3 4 5 6 7 8 9\n");
    for (int i = 0; i < 10; ++i) {
        white();
        put_char(static_cast<char>('A' + i));
        put_char(' ');
        for (int j = 0; j < 10; ++j) {
            bool is_cursor = (pozycja[0] == i && pozycja[1] == j);
            if (is_cursor) set_attr(ATTR_INVERTED);
            else white();

            if (cheats == 1 && is_cursor && t[i][j] != 0) {
                set_attr(ATTR_BG_GREEN);
            }

            if (plan[1][i][j] == 0) {
                print("~ ");
            } else {
                if (plan[1][i][j] == 2) {
                    if (is_cursor) set_attr(ATTR_BG_RED);
                    else red();
                }
                print("X ");
                white();
            }
        }
        white();
        put_char('\n');
    }
}

void render() {
    cls();

    switch (state) {
    case STATE_MENU: {
        white();
        print("CSHIPS. WORIE PRODUCTIONS\n\n");
        const char* items[4] = {
            "NOWA GRA        ",
            "KONTYNUUJ       ",
            "NAJLEPSZE WYNIKI",
            "WYJSCIE         "
        };
        for (int i = 0; i < 4; ++i) {
            set_attr(menu_choice == i ? ATTR_INVERTED : ATTR_WHITE);
            print(items[i]);
            white();
            put_char('\n');
        }
        break;
    }

    case STATE_PLACE: {
        clamp_placement_cursor();
        bool bad = placement_overlaps(pozycja[0], pozycja[1], statek);

        white();
        print("  0 1 2 3 4 5 6 7 8 9\n");
        for (int i = 0; i < 10; ++i) {
            white();
            put_char(static_cast<char>('A' + i));
            put_char(' ');
            for (int j = 0; j < 10; ++j) {
                if (cell_in_ship_preview(i, j, pozycja[0], pozycja[1], statek)) {
                    set_attr(bad ? ATTR_BG_RED : ATTR_INVERTED);
                } else {
                    white();
                }

                if (p[i][j] == 0) print("~ ");
                else if (p[i][j] == 1) print("& ");
                else if (p[i][j] == 2) print("v ");
                else if (p[i][j] == 3) print("V ");
                else if (p[i][j] == 4) print("< ");
                else if (p[i][j] == 5) print("> ");
                white();
            }
            put_char('\n');
        }

        print("\nRozstaw swoje statki.\n\nRozstawiasz statek:\t");
        if (statek == 1)      print("&  (1x1)");
        else if (statek == 2) print("v  (2x1)\n\t\t\tv");
        else if (statek == 3) print("V  (3x1)\n\t\t\tV\n\t\t\tV");
        else if (statek == 4) print("<< (1x2)");
        else if (statek == 5) print(">>> (1x3)");
        break;
    }

    case STATE_PLAY:
    case STATE_TURN_RESULT: {
        draw_enemy_radar();
        put_char('\n');
        draw_player_board();

        if (msg_player[0]) {
            put_char('\n');
            set_attr(msg_player_attr);
            print(msg_player);
            white();
        }
        if (msg_com[0]) {
            put_char('\n');
            set_attr(msg_com_attr);
            print(msg_com);
            white();
        }
        if (state == STATE_TURN_RESULT) {
            put_char('\n');
            white();
            print("[Nacisnij Enter / Spacje aby kontynuowac]");
        }
        break;
    }

    case STATE_CONFIRM_QUIT: {
        white();
        print("Czy na pewno chcesz opuscic gre?\n\n");
        set_attr(confirm_choice == 0 ? ATTR_INVERTED : ATTR_WHITE);
        print("TAK");
        white();
        print("\t");
        set_attr(confirm_choice == 1 ? ATTR_INVERTED : ATTR_WHITE);
        print("NIE");
        white();
        break;
    }

    case STATE_CONFIRM_SAVE: {
        white();
        print("Czy chcesz zapisac swoja gre?\n\n");
        set_attr(confirm_choice == 0 ? ATTR_INVERTED : ATTR_WHITE);
        print("TAK");
        white();
        print("\t");
        set_attr(confirm_choice == 1 ? ATTR_INVERTED : ATTR_WHITE);
        print("NIE");
        white();
        break;
    }

    case STATE_CONSOLE: {
        white();
        print("Konsola otwarta. Wpisz polecenie: ");
        green();
        print(input_buf);
        set_attr(ATTR_INVERTED);
        put_char(' ');
        white();
        print("\n\nDostepne komendy: /cheat, /win, /lose, /hscr\n");
        print("[Enter] Zatwierdz   [Esc] Anuluj");
        break;
    }

    case STATE_GAME_OVER: {
        if (player_won) {
            green();
            print("Gratuluje! Wygrales!\n\n");
        } else {
            red();
            print("Przegrales!\n\n");
        }
        white();
        print("Twoj wynik to: ");
        print_int(points);
        print("\n\nPodaj swoje imie (max 5 znakow): ");
        green();
        print(input_buf);
        set_attr(ATTR_INVERTED);
        put_char(' ');
        white();
        break;
    }

    case STATE_HIGHSCORES: {
        white();
        print("NAJLEPSZE WYNIKI\n\n");
        int shown = (hsc_count < 10) ? hsc_count : 10;
        if (shown == 0) {
            print("Brak zapisanych wynikow.\n");
        } else {
            for (int i = 0; i < shown; ++i) {
                print_int(i + 1);
                print(".\t");
                print_int(hsc_entries[i].score);
                print("\t");
                print(hsc_entries[i].name);
                put_char('\n');
            }
        }
        print("\n[Nacisnij dowolny klawisz aby wrocic]");
        break;
    }

    case STATE_MESSAGE: {
        white();
        print(msg_notice);
        print("\n\n[Nacisnij dowolny klawisz]");
        break;
    }

    case STATE_EXITED: {
        white();
        print("CSHIPS. WORIE PRODUCTIONS\n\n");
        print("Dziekujemy za gre!\n\n");
        print("[Nacisnij dowolny klawisz aby uruchomic ponownie]");
        break;
    }
    }
}

void show_notice(const char* text, GameState return_to) {
    str_copy(msg_notice, text, sizeof(msg_notice));
    next_state_after_msg = return_to;
    state = STATE_MESSAGE;
}

void place_ship_at_cursor() {
    clamp_placement_cursor();
    int r = pozycja[0], c = pozycja[1];
    bool placed = false;

    if (statek == 1) {
        if (p[r][c] == 0) {
            p[r][c] = 1;
            l[1]++;
            placed = true;
        } else if (p[r][c] == 1 && l[1] > 0) {
            p[r][c] = 0;
            l[1]--;
        }
    } else if (statek == 2 && r >= 1) {
        if (p[r][c] == 0 && p[r - 1][c] == 0) {
            p[r][c] = 2;
            p[r - 1][c] = 2;
            l[2]++;
            placed = true;
        } else if (p[r][c] == 2 && p[r - 1][c] == 2 && l[2] > 0) {
            p[r][c] = 0;
            p[r - 1][c] = 0;
            l[2]--;
        }
    } else if (statek == 3 && r >= 2) {
        if (p[r][c] == 0 && p[r - 1][c] == 0 && p[r - 2][c] == 0) {
            p[r][c] = 3;
            p[r - 1][c] = 3;
            p[r - 2][c] = 3;
            l[3]++;
            placed = true;
        }
    } else if (statek == 4 && c >= 1) {
        if (p[r][c] == 0 && p[r][c - 1] == 0) {
            p[r][c] = 4;
            p[r][c - 1] = 4;
            l[4]++;
            placed = true;
        } else if (p[r][c] == 4 && p[r][c - 1] == 4 && l[4] > 0) {
            p[r][c] = 0;
            p[r][c - 1] = 0;
            l[4]--;
        }
    } else if (statek == 5 && c >= 2) {
        if (p[r][c] == 0 && p[r][c - 1] == 0 && p[r][c - 2] == 0) {
            p[r][c] = 5;
            p[r][c - 1] = 5;
            p[r][c - 2] = 5;
            l[5]++;
            placed = true;
        } else if (p[r][c] == 5 && p[r][c - 1] == 5 && p[r][c - 2] == 5 && l[5] > 0) {
            p[r][c] = 0;
            p[r][c - 1] = 0;
            p[r][c - 2] = 0;
            l[5]--;
        }
    }

    if (placed) {
        if (l[1] < 3) statek = 1;
        else if (l[2] < 2) statek = 2;
        else if (l[3] < 1) statek = 3;
        else if (l[4] < 2) statek = 4;
        else if (l[5] < 1) statek = 5;
        else {
            statek = 0;
            pozycja[0] = 0;
            pozycja[1] = 0;
            msg_player[0] = '\0';
            msg_com[0] = '\0';
            state = STATE_PLAY;
            return;
        }
        clamp_placement_cursor();
    }
}

void execute_menu_choice() {
    if (menu_choice == 0) {
        reset_game_state();
        rozstawCOM();
        state = STATE_PLACE;
    } else if (menu_choice == 1) {
        if (load_game_from_storage()) {
            state = STATE_PLAY;
        } else {
            show_notice("Brak zapisanej gry!", STATE_MENU);
        }
    } else if (menu_choice == 2) {
        load_highscores();
        state = STATE_HIGHSCORES;
    } else if (menu_choice == 3) {
        state = STATE_EXITED;
    }
}

void execute_console_command() {
    if (str_eq(input_buf, "/cheat")) {
        cheats = (cheats == 0) ? 1 : 0;
        show_notice(cheats ? "Kody zostaly aktywowane." : "Kody zostaly wylaczone.", prev_state);
    } else if (str_eq(input_buf, "/hscr")) {
        clear_highscores();
        show_notice("Najlepsze wyniki zostaly wyczyszczone.", prev_state);
    } else if (str_eq(input_buf, "/lose") && prev_state == STATE_PLAY) {
        rezygnacja = 1;
        check_game_over();
    } else if (str_eq(input_buf, "/win") && prev_state == STATE_PLAY) {
        memset(t, 0, sizeof(t));
        check_game_over();
    } else {
        state = prev_state;
    }
}

void move_cursor_arrow(int key) {
    switch (key) {
    case KEY_UP:    pozycja[0] = (pozycja[0] < 1) ? 9 : pozycja[0] - 1; break;
    case KEY_DOWN:  pozycja[0] = (pozycja[0] > 8) ? 0 : pozycja[0] + 1; break;
    case KEY_LEFT:  pozycja[1] = (pozycja[1] < 1) ? 9 : pozycja[1] - 1; break;
    case KEY_RIGHT: pozycja[1] = (pozycja[1] > 8) ? 0 : pozycja[1] + 1; break;
    default: break;
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Exported WebAssembly API (called directly from JavaScript)
// ---------------------------------------------------------------------------

WASM_EXPORT void init(uint32_t seed) {
    rng_seed(seed);
    cheats = 0;
    menu_choice = 0;
    reset_game_state();
    rozstawCOM();
    state = STATE_MENU;
    render();
}

WASM_EXPORT void handle_key(int key_code, int char_code) {
    switch (state) {
    case STATE_MENU:
        if (key_code == KEY_UP) {
            menu_choice = (menu_choice == 0) ? 3 : menu_choice - 1;
        } else if (key_code == KEY_DOWN) {
            menu_choice = (menu_choice == 3) ? 0 : menu_choice + 1;
        } else if (key_code == KEY_ENTER || key_code == KEY_SPACE) {
            execute_menu_choice();
        } else if (key_code == KEY_BACKTICK || char_code == '`') {
            prev_state = STATE_MENU;
            input_len = 0;
            input_buf[0] = '\0';
            state = STATE_CONSOLE;
        }
        break;

    case STATE_PLACE:
        if (key_code == KEY_UP || key_code == KEY_DOWN || key_code == KEY_LEFT || key_code == KEY_RIGHT) {
            move_cursor_arrow(key_code);
            clamp_placement_cursor();
        } else if (key_code == KEY_ENTER || key_code == KEY_SPACE) {
            place_ship_at_cursor();
        } else if (key_code == KEY_ESC) {
            // If player placed at least 1 ship, start playing; otherwise return to menu.
            int suma = 0;
            for (int i = 0; i < 10; ++i)
                for (int j = 0; j < 10; ++j)
                    suma += p[i][j];
            if (suma > 0) {
                pozycja[0] = 0;
                pozycja[1] = 0;
                state = STATE_PLAY;
            } else {
                state = STATE_MENU;
            }
        }
        break;

    case STATE_PLAY:
        if (key_code == KEY_UP || key_code == KEY_DOWN || key_code == KEY_LEFT || key_code == KEY_RIGHT) {
            move_cursor_arrow(key_code);
        } else if (key_code == KEY_ENTER || key_code == KEY_SPACE) {
            fire_player_shot(pozycja[0], pozycja[1]);
        } else if (key_code == KEY_ESC) {
            confirm_choice = 0;
            state = STATE_CONFIRM_QUIT;
        } else if (key_code == KEY_BACKTICK || char_code == '`') {
            prev_state = STATE_PLAY;
            input_len = 0;
            input_buf[0] = '\0';
            state = STATE_CONSOLE;
        }
        break;

    case STATE_TURN_RESULT:
        if (!check_game_over()) {
            state = STATE_PLAY;
            // If user pressed an arrow key directly to keep moving, apply it immediately!
            if (key_code == KEY_UP || key_code == KEY_DOWN || key_code == KEY_LEFT || key_code == KEY_RIGHT) {
                move_cursor_arrow(key_code);
            }
        }
        break;

    case STATE_CONFIRM_QUIT:
        if (key_code == KEY_LEFT) confirm_choice = 0;
        else if (key_code == KEY_RIGHT) confirm_choice = 1;
        else if (key_code == KEY_ESC) state = STATE_PLAY;
        else if (key_code == KEY_ENTER || key_code == KEY_SPACE) {
            if (confirm_choice == 1) {
                state = STATE_PLAY;
            } else {
                confirm_choice = 0;
                state = STATE_CONFIRM_SAVE;
            }
        }
        break;

    case STATE_CONFIRM_SAVE:
        if (key_code == KEY_LEFT) confirm_choice = 0;
        else if (key_code == KEY_RIGHT) confirm_choice = 1;
        else if (key_code == KEY_ESC) state = STATE_PLAY;
        else if (key_code == KEY_ENTER || key_code == KEY_SPACE) {
            rezygnacja = 2;
            if (confirm_choice == 0) {
                save_game_to_storage();
                show_notice("Zapis pomyslny!", STATE_MENU);
            } else {
                state = STATE_MENU;
            }
        }
        break;

    case STATE_CONSOLE:
        if (key_code == KEY_ESC) {
            state = prev_state;
        } else if (key_code == KEY_ENTER) {
            execute_console_command();
        } else if (key_code == KEY_BACKSPACE) {
            if (input_len > 0) input_buf[--input_len] = '\0';
        } else if (char_code >= 32 && char_code <= 126 && input_len < 24) {
            input_buf[input_len++] = static_cast<char>(char_code);
            input_buf[input_len] = '\0';
        }
        break;

    case STATE_GAME_OVER:
        if (key_code == KEY_ENTER) {
            if (input_len == 0) {
                str_copy(input_buf, "GRACZ", sizeof(input_buf));
            }
            append_highscore(input_buf, points);
            rezygnacja = 0;
            load_highscores();
            state = STATE_HIGHSCORES;
        } else if (key_code == KEY_BACKSPACE) {
            if (input_len > 0) input_buf[--input_len] = '\0';
        } else if (char_code > 32 && char_code <= 126 && input_len < 5) {
            // Original capped name to 5 non-whitespace chars
            input_buf[input_len++] = static_cast<char>(char_code);
            input_buf[input_len] = '\0';
        }
        break;

    case STATE_HIGHSCORES:
        state = STATE_MENU;
        break;

    case STATE_MESSAGE:
        state = next_state_after_msg;
        break;

    case STATE_EXITED:
        reset_game_state();
        rozstawCOM();
        menu_choice = 0;
        state = STATE_MENU;
        break;
    }

    render();
}

// Optional mouse/touch hover on virtual console cell (row, col)
WASM_EXPORT void handle_cell_hover(int screen_row, int screen_col) {
    bool changed = false;
    if (state == STATE_MENU) {
        if (screen_row >= 2 && screen_row <= 5 && screen_col < 18) {
            int idx = screen_row - 2;
            if (menu_choice != idx) {
                menu_choice = idx;
                changed = true;
            }
        }
    } else if (state == STATE_PLACE || state == STATE_PLAY) {
        // Board occupies rows 1..10, cols 2..21 (2 chars per cell: "~ ")
        if (screen_row >= 1 && screen_row <= 10 && screen_col >= 2 && screen_col <= 21) {
            int br = screen_row - 1;
            int bc = (screen_col - 2) / 2;
            if (br >= 0 && br <= 9 && bc >= 0 && bc <= 9) {
                if (state == STATE_PLACE) {
                    if (statek == 2 && br < 1) br = 1;
                    if (statek == 3 && br < 2) br = 2;
                    if (statek == 4 && bc < 1) bc = 1;
                    if (statek == 5 && bc < 2) bc = 2;
                }
                if (pozycja[0] != br || pozycja[1] != bc) {
                    pozycja[0] = br;
                    pozycja[1] = bc;
                    changed = true;
                }
            }
        }
    } else if (state == STATE_CONFIRM_QUIT || state == STATE_CONFIRM_SAVE) {
        if (screen_row == 2) {
            int c = (screen_col < 6) ? 0 : 1;
            if (confirm_choice != c) {
                confirm_choice = c;
                changed = true;
            }
        }
    }
    if (changed) render();
}

// Optional mouse/touch click on virtual console cell (row, col)
WASM_EXPORT void handle_cell_click(int screen_row, int screen_col) {
    if (state == STATE_MENU) {
        if (screen_row >= 2 && screen_row <= 5 && screen_col < 18) {
            menu_choice = screen_row - 2;
            execute_menu_choice();
            render();
        }
    } else if (state == STATE_PLACE) {
        if (screen_row >= 1 && screen_row <= 10 && screen_col >= 2 && screen_col <= 21) {
            int br = screen_row - 1;
            int bc = (screen_col - 2) / 2;
            if (statek == 2 && br < 1) br = 1;
            if (statek == 3 && br < 2) br = 2;
            if (statek == 4 && bc < 1) bc = 1;
            if (statek == 5 && bc < 2) bc = 2;
            pozycja[0] = br;
            pozycja[1] = bc;
            place_ship_at_cursor();
            render();
        }
    } else if (state == STATE_PLAY) {
        if (screen_row >= 1 && screen_row <= 10 && screen_col >= 2 && screen_col <= 21) {
            int br = screen_row - 1;
            int bc = (screen_col - 2) / 2;
            pozycja[0] = br;
            pozycja[1] = bc;
            fire_player_shot(br, bc);
            render();
        }
    } else if (state == STATE_CONFIRM_QUIT || state == STATE_CONFIRM_SAVE) {
        if (screen_row == 2) {
            confirm_choice = (screen_col < 6) ? 0 : 1;
            handle_key(KEY_ENTER, 0);
        }
    } else if (state == STATE_TURN_RESULT || state == STATE_HIGHSCORES ||
               state == STATE_MESSAGE || state == STATE_EXITED) {
        handle_key(KEY_ENTER, 0);
    }
}

WASM_EXPORT int get_screen_cols() { return SCREEN_COLS; }
WASM_EXPORT int get_screen_rows() { return SCREEN_ROWS; }
WASM_EXPORT const uint8_t* get_screen_chars_ptr() { return screen_chars; }
WASM_EXPORT const uint8_t* get_screen_attrs_ptr() { return screen_attrs; }
WASM_EXPORT int get_state()  { return static_cast<int>(state); }
WASM_EXPORT int get_points() { return points; }
WASM_EXPORT int get_cheats() { return cheats; }
