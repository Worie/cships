// CShips — minimalny port do WebAssembly (czyste C++ -> wasm32, bez stdlib i bez Emscriptena)
// Cel: najprostszy mozliwy most miedzy oryginalnym kodem z src/ a przegladarka.
// Logika gry i oryginalne nalecialosci zostaly zachowane celowo bez refaktoryzacji.

#include <stdint.h>

// ---------------------------------------------------------------------------
// 1. Minimalny runtime dla flagi -nostdlib
//    Kompilator przy optymalizacji (-Oz/-O2) potrafi zamienic petle zerujace
//    na wywolania memset/memcpy. Bez stdlib musimy dostarczyc je sami.
// ---------------------------------------------------------------------------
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

// ---------------------------------------------------------------------------
// 2. Importy z JavaScript (to, czego Wasm sam nie potrafi: losowanie i zapis)
//    Te funkcje JS przekaze w obiekcie `imports.env` przy ladowaniu .wasm.
// ---------------------------------------------------------------------------
__attribute__((import_module("env"), import_name("js_rand")))
extern int js_rand();

__attribute__((import_module("env"), import_name("js_save")))
extern void js_save(int slot, const char* ptr, int len);

__attribute__((import_module("env"), import_name("js_load")))
extern int js_load(int slot, char* ptr, int max_len);

} // extern "C"

// Makro wystawiajace funkcje C++ do obiektu `instance.exports` w JS.
// - extern "C" wylacza name mangling C++ (zamiast _Z4initv mamy po prostu "init")
// - visibility("default") oznacza symbol do eksportu przy -Wl,--export-dynamic
#define WASM_EXPORT extern "C" __attribute__((visibility("default")))

// ---------------------------------------------------------------------------
// 3. Wirtualna konsola Windows (zamiast <windows.h> i std::cout)
//    Dwie plaskie tablice w pamieci liniowej Wasm: znaki ASCII i oryginalne
//    kody kolorow z SetConsoleTextAttribute (7, 2, 1, 9, 12, 240, 64, 32).
// ---------------------------------------------------------------------------
constexpr int COLS = 64;
constexpr int ROWS = 27;

uint8_t screen_chars[ROWS * COLS];
uint8_t screen_attrs[ROWS * COLS];
int cur_r = 0, cur_c = 0;
uint8_t cur_attr = 7;

void cls() {
    for (int i = 0; i < ROWS * COLS; ++i) {
        screen_chars[i] = ' ';
        screen_attrs[i] = 7;
    }
    cur_r = 0;
    cur_c = 0;
    cur_attr = 7;
}

void set_attr(uint8_t a) { cur_attr = a; }
void white() { cur_attr = 7; }
void green() { cur_attr = 2; }
void blue()  { cur_attr = 1; }
void red()   { cur_attr = 12; }

void putc_screen(char ch) {
    if (ch == '\n') { cur_r++; cur_c = 0; return; }
    if (ch == '\t') {
        int next = ((cur_c / 8) + 1) * 8;
        while (cur_c < next && cur_c < COLS) putc_screen(' ');
        return;
    }
    if (cur_r >= 0 && cur_r < ROWS && cur_c >= 0 && cur_c < COLS) {
        screen_chars[cur_r * COLS + cur_c] = static_cast<uint8_t>(ch);
        screen_attrs[cur_r * COLS + cur_c] = cur_attr;
    }
    cur_c++;
}

void prints(const char* s) { while (*s) putc_screen(*s++); }

void printi(int v) {
    char tmp[16];
    int n = 0;
    if (v < 0) { putc_screen('-'); v = -v; }
    if (v == 0) { putc_screen('0'); return; }
    while (v > 0) { tmp[n++] = static_cast<char>('0' + (v % 10)); v /= 10; }
    while (n > 0) putc_screen(tmp[--n]);
}

// ---------------------------------------------------------------------------
// 4. Stan gry (te same tablice co w oryginalnym src/funkcje.cpp)
// ---------------------------------------------------------------------------
enum State {
    ST_MENU,
    ST_PLACE,
    ST_PLAY,
    ST_TURN_MSG,
    ST_QUIT_ASK,
    ST_SAVE_ASK,
    ST_CONSOLE,
    ST_GAMEOVER,
    ST_SCORES,
    ST_NOTICE
};

constexpr int GORA = 72, DOL = 80, LEWO = 75, PRAWO = 77;

int t[10][10];
int p[10][10];
int l[6], lCOM[6];
int lokal[2][6][3][3][2];
int plan[2][10][10];
int pozycja[2];
int points = 200;
int cheats = 0;
int rezygnacja = 0;

State state = ST_MENU;
State prev_state = ST_MENU;
State after_notice = ST_MENU;
int choice = 0;
int statek = 1;
int won = 0;

char msg1[64], msg2[80], notice[64];
uint8_t msg1_attr = 7, msg2_attr = 7;
char input_buf[24];
int input_len = 0;
char io_buf[4096];

// Proste pomocniki do tekstu (zamiast <string> i <fstream>)
void scopy(char* dst, const char* src) {
    int i = 0;
    while (src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

bool seq(const char* a, const char* b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

int buf_put_int(char* b, int pos, int v) {
    char tmp[16]; int n = 0;
    if (v < 0) { b[pos++] = '-'; v = -v; }
    if (v == 0) { b[pos++] = '0'; return pos; }
    while (v > 0) { tmp[n++] = static_cast<char>('0' + (v % 10)); v /= 10; }
    while (n > 0) b[pos++] = tmp[--n];
    return pos;
}

int buf_put_str(char* b, int pos, const char* s) {
    while (*s) b[pos++] = *s++;
    return pos;
}

bool buf_read_int(const char* b, int len, int& pos, int& out) {
    while (pos < len && (b[pos] == ' ' || b[pos] == '\t' || b[pos] == '\r' || b[pos] == '\n')) pos++;
    if (pos >= len) return false;
    bool neg = false;
    if (b[pos] == '-') { neg = true; pos++; }
    if (pos >= len || b[pos] < '0' || b[pos] > '9') return false;
    int v = 0;
    while (pos < len && b[pos] >= '0' && b[pos] <= '9') v = v * 10 + (b[pos++] - '0');
    out = neg ? -v : v;
    return true;
}

bool buf_read_word(const char* b, int len, int& pos, char* out, int cap) {
    while (pos < len && (b[pos] == ' ' || b[pos] == '\t' || b[pos] == '\r' || b[pos] == '\n')) pos++;
    if (pos >= len) return false;
    int n = 0;
    while (pos < len && b[pos] > ' ') {
        if (n < cap - 1) out[n++] = b[pos];
        pos++;
    }
    out[n] = '\0';
    return n > 0;
}

// ---------------------------------------------------------------------------
// 5. Logika gry przeniesiona bezposrednio z src/funkcje.cpp
// ---------------------------------------------------------------------------
void rozstawCOM() {
    for (int s = 1; s < 6; s++) {
        switch (s) {
        case 1:
            do {
                int a = js_rand() % 10, b = js_rand() % 10;
                if (t[a][b] == 0) {
                    lokal[0][s][lCOM[s]][0][0] = a;
                    lokal[0][s][lCOM[s]][0][1] = b;
                    t[a][b] = 1;
                    lCOM[s]++;
                }
            } while (lCOM[s] < 3);
            break;
        case 2:
            do {
                int a = js_rand() % 10, b = js_rand() % 10;
                if (t[a][b] == 0 && (a < 9 && t[a + 1][b] == 0)) {
                    t[a][b] = 2; t[a + 1][b] = 2;
                    lokal[0][s][lCOM[s]][0][0] = a;     lokal[0][s][lCOM[s]][0][1] = b;
                    lokal[0][s][lCOM[s]][1][0] = a + 1; lokal[0][s][lCOM[s]][1][1] = b;
                    lCOM[s]++;
                }
            } while (lCOM[s] < 2);
            break;
        case 3:
            do {
                int a = js_rand() % 10, b = js_rand() % 10;
                if (t[a][b] == 0 && (a < 9 && t[a + 1][b] == 0) && (a > 0 && t[a - 1][b] == 0)) {
                    t[a - 1][b] = 3; t[a][b] = 3; t[a + 1][b] = 3;
                    lokal[0][s][lCOM[s]][0][0] = a;     lokal[0][s][lCOM[s]][0][1] = b;
                    lokal[0][s][lCOM[s]][1][0] = a + 1; lokal[0][s][lCOM[s]][1][1] = b;
                    lokal[0][s][lCOM[s]][2][0] = a - 1; lokal[0][s][lCOM[s]][2][1] = b;
                    lCOM[s]++;
                }
            } while (lCOM[s] < 1);
            break;
        case 4:
            do {
                int a = js_rand() % 10, b = js_rand() % 10;
                if (t[a][b] == 0 && (b < 9 && t[a][b + 1] == 0)) {
                    lokal[0][s][lCOM[s]][0][0] = a; lokal[0][s][lCOM[s]][0][1] = b;
                    lokal[0][s][lCOM[s]][1][0] = a; lokal[0][s][lCOM[s]][1][1] = b + 1;
                    t[a][b] = 4; t[a][b + 1] = 4;
                    lCOM[s]++;
                }
            } while (lCOM[s] < 2);
            break;
        case 5:
            do {
                int a = js_rand() % 10, b = js_rand() % 10;
                if (t[a][b] == 0 && (b < 9 && t[a][b + 1] == 0) && (b > 0 && t[a][b - 1] == 0)) {
                    lokal[0][s][lCOM[s]][0][0] = a; lokal[0][s][lCOM[s]][0][1] = b;
                    lokal[0][s][lCOM[s]][1][0] = a; lokal[0][s][lCOM[s]][1][1] = b + 1;
                    lokal[0][s][lCOM[s]][2][0] = a; lokal[0][s][lCOM[s]][2][1] = b - 1;
                    t[a][b - 1] = 5; t[a][b] = 5; t[a][b + 1] = 5;
                    lCOM[s]++;
                }
            } while (lCOM[s] < 1);
            break;
        }
    }
}

void reset_all() {
    rezygnacja = 0;
    points = 200;
    pozycja[0] = 0; pozycja[1] = 0;
    statek = 1;
    msg1[0] = '\0'; msg2[0] = '\0';
    for (int i = 0; i < 6; i++) { l[i] = 0; lCOM[i] = 0; }
    memset(lokal, 0, sizeof(lokal));
    memset(t, 0, sizeof(t));
    memset(p, 0, sizeof(p));
    memset(plan, 0, sizeof(plan));
    rozstawCOM();
}

void save_game() {
    int pos = 0;
    for (int i = 0; i < 10; i++) for (int j = 0; j < 10; j++) { pos = buf_put_int(io_buf, pos, p[i][j]); io_buf[pos++] = ' '; }
    io_buf[pos++] = '\n';
    for (int i = 0; i < 10; i++) for (int j = 0; j < 10; j++) { pos = buf_put_int(io_buf, pos, t[i][j]); io_buf[pos++] = ' '; }
    for (int i = 0; i < 2; i++) for (int j = 0; j < 6; j++) for (int h = 0; h < 3; h++) for (int k = 0; k < 3; k++) for (int z = 0; z < 2; z++) {
        pos = buf_put_int(io_buf, pos, lokal[i][j][h][k][z]); io_buf[pos++] = ' ';
    }
    io_buf[pos++] = '\n';
    for (int i = 0; i < 2; i++) for (int j = 0; j < 10; j++) for (int h = 0; h < 10; h++) { pos = buf_put_int(io_buf, pos, plan[i][j][h]); io_buf[pos++] = ' '; }
    io_buf[pos++] = '\n';
    pos = buf_put_int(io_buf, pos, pozycja[0]); io_buf[pos++] = ' ';
    pos = buf_put_int(io_buf, pos, pozycja[1]); io_buf[pos++] = '\n';
    pos = buf_put_int(io_buf, pos, points); io_buf[pos++] = '\n';
    js_save(0, io_buf, pos);
}

bool load_game() {
    int len = js_load(0, io_buf, sizeof(io_buf) - 1);
    if (len <= 0) return false;
    int pos = 0;
    for (int i = 0; i < 10; i++) for (int j = 0; j < 10; j++) if (!buf_read_int(io_buf, len, pos, p[i][j])) return false;
    for (int i = 0; i < 10; i++) for (int j = 0; j < 10; j++) if (!buf_read_int(io_buf, len, pos, t[i][j])) return false;
    for (int i = 0; i < 2; i++) for (int j = 0; j < 6; j++) for (int h = 0; h < 3; h++) for (int k = 0; k < 3; k++) for (int z = 0; z < 2; z++)
        if (!buf_read_int(io_buf, len, pos, lokal[i][j][h][k][z])) return false;
    for (int i = 0; i < 2; i++) for (int j = 0; j < 10; j++) for (int h = 0; h < 10; h++)
        if (!buf_read_int(io_buf, len, pos, plan[i][j][h])) return false;
    if (!buf_read_int(io_buf, len, pos, pozycja[0])) return false;
    if (!buf_read_int(io_buf, len, pos, pozycja[1])) return false;
    if (!buf_read_int(io_buf, len, pos, points)) return false;
    rezygnacja = 0;
    return true;
}

void save_score(const char* name) {
    int len = js_load(1, io_buf, sizeof(io_buf) - 64);
    if (len < 0) len = 0;
    int pos = len;
    pos = buf_put_str(io_buf, pos, name);
    io_buf[pos++] = '\t';
    pos = buf_put_int(io_buf, pos, points);
    io_buf[pos++] = '\n';
    js_save(1, io_buf, pos);
}

void shotCOM() {
    for (;;) {
        int a = js_rand() % 10, b = js_rand() % 10;
        if (plan[0][a][b] == 1) continue;
        int pos = 0;
        pos = buf_put_str(msg2, pos, "Przeciwnik strzela w punkt ");
        msg2[pos++] = static_cast<char>('A' + a);
        msg2[pos++] = ':';
        pos = buf_put_int(msg2, pos, b);
        if (p[a][b] == 0) {
            pos = buf_put_str(msg2, pos, " i nie trafia w zaden obiekt!");
            plan[0][a][b] = 1;
            msg2_attr = 7;
        } else {
            pos = buf_put_str(msg2, pos, " i trafia!");
            p[a][b] = 0;
            points -= 3;
            plan[0][a][b] = 2;
            msg2_attr = 12;
        }
        msg2[pos] = '\0';
        break;
    }
}

void fire_player() {
    int r = pozycja[0], c = pozycja[1];
    if (plan[1][r][c] != 0) {
        scopy(msg1, "Juz tutaj strzelales!");
        msg1_attr = 7;
        msg2[0] = '\0';
        return;
    }
    plan[1][r][c] = 1;
    int s = t[r][c];
    if (s != 0) {
        plan[1][r][c] = 2;
        msg1_attr = 2;
        t[r][c] = 0;
        if (s == 1) {
            points += 1;
            scopy(msg1, "Ha! Trafiony zatopiony!");
        } else if (s == 2 || s == 4) {
            bool sunk = false;
            for (int i = 0; i < 2; i++) {
                int r0 = lokal[0][s][i][0][0], c0 = lokal[0][s][i][0][1];
                int r1 = lokal[0][s][i][1][0], c1 = lokal[0][s][i][1][1];
                if ((r0 == r && c0 == c) || (r1 == r && c1 == c)) {
                    if (t[r0][c0] == 0 && t[r1][c1] == 0) { points += 2; sunk = true; }
                }
            }
            scopy(msg1, sunk ? "Ha! Trafiony zatopiony!" : "Trafiony!");
        } else if (s == 3 || s == 5) {
            int r0 = lokal[0][s][0][0][0], c0 = lokal[0][s][0][0][1];
            int r1 = lokal[0][s][0][1][0], c1 = lokal[0][s][0][1][1];
            int r2 = lokal[0][s][0][2][0], c2 = lokal[0][s][0][2][1];
            if (t[r0][c0] == 0 && t[r1][c1] == 0 && t[r2][c2] == 0) {
                points += 5;
                scopy(msg1, "Ha! Trafiony zatopiony!");
            } else {
                scopy(msg1, "Trafiony!");
            }
        }
    } else {
        points--;
        msg1_attr = 7;
        scopy(msg1, "Pudlo!");
    }
    shotCOM();
    state = ST_TURN_MSG;
}

bool check_end() {
    int sumaP = 0, sumaCOM = 0;
    for (int i = 0; i < 10; i++)
        for (int j = 0; j < 10; j++) { sumaCOM += t[i][j]; sumaP += p[i][j]; }
    if (rezygnacja == 1) sumaP = 0;
    if (sumaCOM == 0 || sumaP == 0) {
        won = (sumaCOM == 0 && rezygnacja != 1) ? 1 : 0;
        input_len = 0; input_buf[0] = '\0';
        state = ST_GAMEOVER;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// 6. Rysowanie ekranu do tablic screen_chars / screen_attrs
// ---------------------------------------------------------------------------
void showP() {
    white(); prints("  0 1 2 3 4 5 6 7 8 9\n");
    for (int i = 0; i < 10; i++) {
        white(); putc_screen(static_cast<char>('A' + i)); putc_screen(' ');
        for (int j = 0; j < 10; j++) {
            green();
            if (plan[0][i][j] == 1) { set_attr(9); prints("X "); white(); continue; }
            if (plan[0][i][j] == 2) { red(); prints("X "); white(); continue; }
            if (p[i][j] == 0) { blue(); prints("~ "); }
            else if (p[i][j] == 1) prints("& ");
            else if (p[i][j] == 2) prints("v ");
            else if (p[i][j] == 3) prints("V ");
            else if (p[i][j] == 4) prints("< ");
            else if (p[i][j] == 5) prints("> ");
            white();
        }
        putc_screen('\n');
    }
}

void render() {
    cls();
    if (state == ST_MENU) {
        prints("CSHIPS. WORIE PRODUCTIONS\n\n");
        const char* opts[4] = { "NOWA GRA        ", "KONTYNUUJ       ", "NAJLEPSZE WYNIKI", "WYJSCIE         " };
        for (int i = 0; i < 4; i++) {
            if (choice == i) set_attr(240); else white();
            prints(opts[i]); white(); putc_screen('\n');
        }
    } else if (state == ST_PLACE) {
        prints("  0 1 2 3 4 5 6 7 8 9\n");
        int r = pozycja[0], c = pozycja[1];
        for (int i = 0; i < 10; i++) {
            white(); putc_screen(static_cast<char>('A' + i)); putc_screen(' ');
            for (int j = 0; j < 10; j++) {
                bool on = (statek == 1 && i == r && j == c)
                       || (statek == 2 && j == c && (i == r || i == r - 1))
                       || (statek == 3 && j == c && (i == r || i == r - 1 || i == r - 2))
                       || (statek == 4 && i == r && (j == c || j == c - 1))
                       || (statek == 5 && i == r && (j == c || j == c - 1 || j == c - 2));
                if (on) {
                    bool bad = (statek == 1 && p[r][c] != 0)
                            || (statek == 2 && (r < 1 || p[r][c] != 0 || p[r - 1][c] != 0))
                            || (statek == 3 && (r < 2 || p[r][c] != 0 || p[r - 1][c] != 0 || p[r - 2][c] != 0))
                            || (statek == 4 && (c < 1 || p[r][c] != 0 || p[r][c - 1] != 0))
                            || (statek == 5 && (c < 2 || p[r][c] != 0 || p[r][c - 1] != 0 || p[r][c - 2] != 0));
                    set_attr(bad ? 64 : 240);
                }
                if (p[i][j] == 0) prints("~ ");
                else if (p[i][j] == 1) prints("& ");
                else if (p[i][j] == 2) prints("v ");
                else if (p[i][j] == 3) prints("V ");
                else if (p[i][j] == 4) prints("< ");
                else if (p[i][j] == 5) prints("> ");
                white();
            }
            putc_screen('\n');
        }
        prints("\nRozstaw swoje statki.\n\nRozstawiasz statek:\t");
        if (statek == 1) prints("& ");
        else if (statek == 2) prints("v\n\t\t\tv ");
        else if (statek == 3) prints("V\n\t\t\tV\n\t\t\tV ");
        else if (statek == 4) prints("<< ");
        else if (statek == 5) prints(">>> ");
    } else if (state == ST_PLAY || state == ST_TURN_MSG) {
        white(); prints("  0 1 2 3 4 5 6 7 8 9\n");
        for (int i = 0; i < 10; i++) {
            white(); putc_screen(static_cast<char>('A' + i)); putc_screen(' ');
            for (int j = 0; j < 10; j++) {
                bool cur = (pozycja[0] == i && pozycja[1] == j);
                if (cur) set_attr(240); else white();
                if (cheats == 1 && cur && t[i][j] != 0) set_attr(32);
                if (plan[1][i][j] == 0) prints("~ ");
                else {
                    if (plan[1][i][j] == 2) { if (cur) set_attr(64); else red(); }
                    prints("X "); white();
                }
            }
            white(); putc_screen('\n');
        }
        putc_screen('\n'); showP();
        if (msg1[0]) { putc_screen('\n'); set_attr(msg1_attr); prints(msg1); white(); }
        if (msg2[0]) { putc_screen('\n'); set_attr(msg2_attr); prints(msg2); white(); }
        if (state == ST_TURN_MSG) prints("\n[Enter aby kontynuowac]");
    } else if (state == ST_QUIT_ASK || state == ST_SAVE_ASK) {
        prints(state == ST_QUIT_ASK ? "Czy na pewno chcesz opuscic gre?\n" : "Czy chcesz zapisac swoja gre?\n");
        if (choice == 0) set_attr(240); prints("TAK"); white(); prints("\t");
        if (choice == 1) set_attr(240); prints("NIE"); white();
    } else if (state == ST_CONSOLE) {
        prints("Konsola otwarta. Wpisz polecenie: ");
        green(); prints(input_buf); set_attr(240); putc_screen(' '); white();
    } else if (state == ST_GAMEOVER) {
        prints(won ? "Gratuluje! Wygrales!\n" : "Przegrales!\n");
        prints("Twoj wynik to: "); printi(points);
        prints("\n\nPodaj swoje imie: ");
        green(); prints(input_buf); set_attr(240); putc_screen(' '); white();
    } else if (state == ST_SCORES) {
        prints("NAJLEPSZE WYNIKI\n\n");
        int len = js_load(1, io_buf, sizeof(io_buf) - 1);
        int pos = 0;
        char gracz[10][16]; int wynik[10]; int cnt = 0;
        for (int i = 0; i < 10; i++) {
            if (!buf_read_word(io_buf, len, pos, gracz[i], 16)) break;
            if (!buf_read_int(io_buf, len, pos, wynik[i])) break;
            cnt++;
        }
        for (int i = 0; i < cnt; i++) {
            printi(i + 1); prints(".\t"); printi(wynik[i]); prints("\t"); prints(gracz[i]); putc_screen('\n');
        }
        if (cnt == 0) prints("Brak wynikow.\n");
    } else if (state == ST_NOTICE) {
        prints(notice);
    }
}

void move_arrow(int key) {
    if (key == GORA)  pozycja[0] = (pozycja[0] < 1) ? 9 : pozycja[0] - 1;
    if (key == DOL)   pozycja[0] = (pozycja[0] > 8) ? 0 : pozycja[0] + 1;
    if (key == LEWO)  pozycja[1] = (pozycja[1] < 1) ? 9 : pozycja[1] - 1;
    if (key == PRAWO) pozycja[1] = (pozycja[1] > 8) ? 0 : pozycja[1] + 1;
}

// ---------------------------------------------------------------------------
// 7. Eksportowane API WebAssembly (jedyne funkcje wywolywane z index.html)
// ---------------------------------------------------------------------------
WASM_EXPORT void init() {
    cheats = 0;
    choice = 0;
    reset_all();
    state = ST_MENU;
    render();
}

WASM_EXPORT void handle_key(int key, int ch) {
    if (state == ST_MENU) {
        if (key == GORA) choice = (choice == 0) ? 3 : choice - 1;
        else if (key == DOL) choice = (choice == 3) ? 0 : choice + 1;
        else if (key == 96 || ch == '`') { prev_state = ST_MENU; input_len = 0; input_buf[0] = '\0'; state = ST_CONSOLE; }
        else if (key == 13) {
            if (choice == 0) { reset_all(); state = ST_PLACE; }
            else if (choice == 1) {
                if (load_game()) state = ST_PLAY;
                else { scopy(notice, "Brak zapisanej gry."); after_notice = ST_MENU; state = ST_NOTICE; }
            }
            else if (choice == 2) { state = ST_SCORES; }
            else if (choice == 3) { scopy(notice, "Koniec gry. Nacisnij dowolny klawisz."); after_notice = ST_MENU; state = ST_NOTICE; }
        }
    } else if (state == ST_PLACE) {
        move_arrow(key);
        if (pozycja[0] == 0 && statek == 2) pozycja[0] = 9;
        if (pozycja[0] < 2 && statek == 3)  pozycja[0] = 9;
        if (pozycja[1] == 0 && statek == 4) pozycja[1] = 9;
        if (pozycja[1] < 2 && statek == 5)  pozycja[1] = 9;

        int r = pozycja[0], c = pozycja[1];
        if (key == 13) {
            if (statek == 1 && p[r][c] == 0) { p[r][c] = 1; l[1]++; }
            else if (statek == 2 && r >= 1 && p[r][c] == 0 && p[r - 1][c] == 0) { p[r][c] = 2; p[r - 1][c] = 2; l[2]++; }
            else if (statek == 3 && r >= 2 && p[r][c] == 0 && p[r - 1][c] == 0 && p[r - 2][c] == 0) { p[r][c] = 3; p[r - 1][c] = 3; p[r - 2][c] = 3; l[3]++; }
            else if (statek == 4 && c >= 1 && p[r][c] == 0 && p[r][c - 1] == 0) { p[r][c] = 4; p[r][c - 1] = 4; l[4]++; }
            else if (statek == 5 && c >= 2 && p[r][c] == 0 && p[r][c - 1] == 0 && p[r][c - 2] == 0) { p[r][c] = 5; p[r][c - 1] = 5; p[r][c - 2] = 5; l[5]++; }

            if (l[1] < 3) statek = 1;
            else if (l[2] < 2) statek = 2;
            else if (l[3] < 1) statek = 3;
            else if (l[4] < 2) statek = 4;
            else if (l[5] < 1) statek = 5;
            else { statek = 0; pozycja[0] = 0; pozycja[1] = 0; state = ST_PLAY; }
        } else if (key == 27) {
            state = ST_PLAY;
        }
    } else if (state == ST_PLAY) {
        move_arrow(key);
        if (key == 13) fire_player();
        else if (key == 27) { choice = 0; state = ST_QUIT_ASK; }
        else if (key == 96 || ch == '`') { prev_state = ST_PLAY; input_len = 0; input_buf[0] = '\0'; state = ST_CONSOLE; }
    } else if (state == ST_TURN_MSG) {
        if (!check_end()) state = ST_PLAY;
    } else if (state == ST_QUIT_ASK) {
        if (key == LEWO) choice = 0;
        else if (key == PRAWO) choice = 1;
        else if (key == 27 || (key == 13 && choice == 1)) state = ST_PLAY;
        else if (key == 13 && choice == 0) { choice = 0; state = ST_SAVE_ASK; }
    } else if (state == ST_SAVE_ASK) {
        if (key == LEWO) choice = 0;
        else if (key == PRAWO) choice = 1;
        else if (key == 27) state = ST_PLAY;
        else if (key == 13 && choice == 1) { choice = 0; state = ST_MENU; }
        else if (key == 13 && choice == 0) { save_game(); scopy(notice, "Zapis pomyslny!"); after_notice = ST_MENU; choice = 0; state = ST_NOTICE; }
    } else if (state == ST_CONSOLE) {
        if (key == 27) state = prev_state;
        else if (key == 8 && input_len > 0) input_buf[--input_len] = '\0';
        else if (key == 13) {
            if (seq(input_buf, "/cheat")) { cheats = !cheats; scopy(notice, cheats ? "Kody aktywowane." : "Kody wylaczone."); after_notice = prev_state; state = ST_NOTICE; }
            else if (seq(input_buf, "/hscr")) { js_save(1, "", 0); scopy(notice, "Wyniki wyczyszczone."); after_notice = prev_state; state = ST_NOTICE; }
            else if (seq(input_buf, "/lose") && prev_state == ST_PLAY) { rezygnacja = 1; check_end(); }
            else if (seq(input_buf, "/win") && prev_state == ST_PLAY) { memset(t, 0, sizeof(t)); check_end(); }
            else state = prev_state;
        } else if (ch >= 32 && ch <= 126 && input_len < 20) {
            input_buf[input_len++] = static_cast<char>(ch);
            input_buf[input_len] = '\0';
        }
    } else if (state == ST_GAMEOVER) {
        if (key == 8 && input_len > 0) input_buf[--input_len] = '\0';
        else if (key == 13) {
            if (input_len == 0) scopy(input_buf, "GRACZ");
            save_score(input_buf);
            choice = 0;
            state = ST_MENU;
        } else if (ch > 32 && ch <= 126 && input_len < 5) {
            input_buf[input_len++] = static_cast<char>(ch);
            input_buf[input_len] = '\0';
        }
    } else if (state == ST_SCORES) {
        state = ST_MENU;
    } else if (state == ST_NOTICE) {
        state = after_notice;
    }

    render();
}

WASM_EXPORT int get_cols() { return COLS; }
WASM_EXPORT int get_rows() { return ROWS; }
WASM_EXPORT const uint8_t* get_chars_ptr() { return screen_chars; }
WASM_EXPORT const uint8_t* get_attrs_ptr() { return screen_attrs; }
