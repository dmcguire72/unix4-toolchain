#define _CRT_SECURE_NO_WARNINGS
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <csignal>

static const char *fname = "ttt.k";

#define KBUF_WORDS 500
#define STM_WORDS  9

static char      board[9];
static uint16_t  stm[STM_WORDS];
static uint16_t *stp = stm;
static uint16_t  kbuf[KBUF_WORDS];
static uint16_t *kend = kbuf;
static uint16_t  cnt, best;
static char     *bestc;

static const uint8_t perms[8][9] = {
    {0,1,2,3,4,5,6,7,8},
    {6,3,0,7,4,1,8,5,2},
    {8,7,6,5,4,3,2,1,0},
    {2,5,8,1,4,7,0,3,6},
    {2,1,0,5,4,3,8,7,6},
    {8,5,2,7,4,1,6,3,0},
    {6,7,8,3,4,5,0,1,2},
    {0,3,6,1,4,7,2,5,8},
};

static const uint8_t lines[8][3] = {
    {0,1,2},{3,4,5},{6,7,8},
    {0,3,6},{1,4,7},{2,5,8},
    {0,4,8},{2,4,6},
};

static size_t write_le16(FILE *f, const uint16_t *buf, size_t count) {
    unsigned char tmp[1024];
    size_t done = 0;
    while (done < count) {
        size_t chunk = count - done;
        if (chunk > sizeof(tmp) / 2) chunk = sizeof(tmp) / 2;
        for (size_t i = 0; i < chunk; i++) {
            tmp[i * 2]     = (unsigned char)(buf[i] & 0xFF);
            tmp[i * 2 + 1] = (unsigned char)((buf[i] >> 8) & 0xFF);
        }
        size_t w = fwrite(tmp, 2, chunk, f);
        done += w;
        if (w < chunk) break;
        buf += chunk;
    }
    return done;
}

static size_t read_le16(FILE *f, uint16_t *buf, size_t max_words) {
    unsigned char tmp[1024];
    size_t done = 0;
    while (done < max_words) {
        size_t chunk = max_words - done;
        if (chunk > sizeof(tmp) / 2) chunk = sizeof(tmp) / 2;
        size_t got = fread(tmp, 1, chunk * 2, f);
        size_t full = got / 2;
        for (size_t i = 0; i < full; i++)
            buf[done + i] = (uint16_t)(tmp[i * 2] | (tmp[i * 2 + 1] << 8));
        done += full;
        if (got < chunk * 2) break;
    }
    return done;
}

static void putc_(int c) { putchar(c); }
static void nl_(void)   { putchar('\n'); }
static void puts_(const char *s) { fputs(s, stdout); fflush(stdout); }

static void putnum(uint16_t n) {
    if (n >= 10) putnum(n / 10);
    putc_('0' + (n % 10));
}

static int getc_(void) {
    int c = getchar();
    if (c == EOF) { nl_(); std::exit(0); }
    return c;
}

static void skipnl(void) {
    int c;
    do { c = getc_(); } while (c != '\n');
}

static int gety(void) {
    int c = getc_();
    int y = (c == 'y');
    if (c != '\n') skipnl();
    return y;
}

static uint16_t hash_board(void) {
    uint16_t r3 = 0;
    for (int p = 0; p < 8; p++) {
        uint16_t r5 = 0;
        for (int i = 0; i < 9; i++)
            r5 = (uint16_t)(r5 * 3 + (uint8_t)board[perms[p][i]]);
        if (r5 > r3) r3 = r5;
    }
    return r3;
}

static int wcheck(int target) {
    for (int l = 0; l < 8; l++) {
        int sum = 0;
        for (int k = 0; k < 3; k++) {
            int c = (uint8_t)board[lines[l][k]];
            if (c == 0) c = 10; /* octal 12 */
            sum += c;
        }
        if (sum == target) return 1;
    }
    return 0;
}

static int fullchk(void) {
    for (int i = 0; i < 9; i++)
        if (board[i] == 0) return 0;
    return 1;
}

static void onint(int sig) {
    (void)sig;
    nl_();
    std::exit(0);
}

static void bye(int sig) {
    (void)sig;
    FILE *f = fopen(fname, "rb");
    if (f) {
        size_t room = (size_t)(kbuf + KBUF_WORDS - kend);
        if (room > 0)
            kend += read_le16(f, kend, room);
        fclose(f);
    }

    /* Matches the PDP-11 r1/r2/r3 compaction & dedup pass */
    uint16_t *r1 = kbuf;
    uint16_t *r2 = kbuf;
    for (;;) {
        if (r2 >= kbuf + KBUF_WORDS) break;
        uint16_t r0 = *r2++;
        if (r0 == 0) break;
        if ((int16_t)r0 < 0) continue;
        for (uint16_t *r3 = kbuf; r3 < r2; ) {
            if (*r3 == 0) break;
            if (*r3 == r0) {
                *r3 = 0xFFFF; /* mov $-1, -2(r3) */
                r3++;
            } else {
                r3++;
            }
        }
        if (r1 < kbuf + KBUF_WORDS)
            *r1++ = r0;
    }
    if (r1 < kbuf + KBUF_WORDS)
        *r1 = 0;

    uint16_t bytes = (uint16_t)((r1 - kbuf) * 2);
    nl_();
    putnum((uint16_t)(bytes / 2));
    puts_(" 'bits' returned\n");

    f = fopen(fname, "wb");
    if (f) {
        write_le16(f, kbuf, bytes / 2);
        fclose(f);
    }
    onint(0);
}

static void game(void) {
newgame:
    puts_("new game\n");
    stp = stm;
    memset(board, 0, sizeof board);

show:
    for (int i = 0; i < 9; i++) {
        char v = board[i];
        if      (v == 0) putc_('1' + i);
        else if (v == 1) putc_('O');
        else             putc_('X');
        if (i == 2 || i == 5 || i == 8) nl_();
    }
    nl_();
    puts_("? ");

    int ch = getc_();
    if (ch != '\n') {
        int idx = ch - '1';
        if (idx < 0 || idx >= 9) goto illegal;
        if (board[idx] != 0)     goto illegal;
        int ch2 = getc_();
        if (ch2 != '\n')         goto illegal;
        board[idx] = 2;
    }

    if (wcheck(6)) goto youwin;
    if (fullchk()) {
        puts_("Draw\n");
        goto newgame;
    }

    cnt = 0;
    best = 0;
    bestc = nullptr;
    for (int i = 0; i < 9; i++) {
        if (board[i] != 0) continue;
        board[i] = 1;
        if (wcheck(3)) goto iwin;
        uint16_t h = hash_board();
        board[i] = 0;

        int known = 0;
        for (uint16_t *p = kbuf; p < kend; p++) {
            if (*p == h) { known = 1; break; }
        }
        if (known) continue;
        if (h == best) continue;
        if (h > best) {
            best = h;
            bestc = &board[i];
        }
        cnt++;
    }

    if (cnt == 0) goto concede;
    if (cnt != 1) stp = stm;
    if (stp < stm + STM_WORDS)
        *stp++ = best;
    if (bestc) *bestc = 1;
    goto show;

illegal:
    puts_("Illegal move\n");
    skipnl();
    goto show;

youwin:
    puts_("You win\n");
    goto learn;

concede:
    puts_("I concede\n");

learn:
    for (uint16_t *p = stm; p < stp && kend < kbuf + KBUF_WORDS; p++)
        *kend++ = *p;
    goto newgame;

iwin:
    puts_("I win\n");
    goto newgame;
}

int main(int argc, char *argv[]) {
    const char *env_kf = getenv("TTT_KNOWLEDGE_FILE");
    if (argc > 1)      fname = argv[1];
    else if (env_kf) fname = env_kf;

    puts_("Tic-Tac-Toe\n");
    puts_("Accumulated knowledge? ");

    if (gety()) {
        FILE *f = fopen(fname, "rb");
        if (f) {
            read_le16(f, kbuf, KBUF_WORDS);
            fclose(f);
        }
    }

    uint16_t *p = kbuf;
    while (p < kbuf + KBUF_WORDS && *p) p++;
    kend = p;

    putnum((uint16_t)(kend - kbuf));
    puts_(" 'bits' of knowledge\n");

    std::signal(SIGINT, bye);
    game();
    return 0;
}