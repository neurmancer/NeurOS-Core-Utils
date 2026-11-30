#define _XOPEN_SOURCE 700

#include <errno.h>
#include <getopt.h>
#include <fcntl.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>

struct document {
    char **lines;
    size_t count;
    size_t capacity;
};

struct row {
    size_t line;
    size_t start;
    size_t end;
};

volatile sig_atomic_t interrupted = 0;
void handle_signal(int signal_number);
void handle_resize(int signal_number);
void usage(FILE *out);
int load(FILE *input, struct document *doc);
char *clean_line(const char *line, size_t length);
void free_document(struct document *doc);
int make_rows(struct document *doc, int width, struct row **rows, size_t *count);
int browse(struct document *doc, const char *name);
void draw(struct document *doc, struct row *rows, size_t count, size_t top, int height, int width, const char *name, int color, const char *message);
int search(struct document *doc, struct row *rows, size_t count, size_t *top, const char *pattern);
int copy_stream(FILE *input);

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    struct document doc = {0};
    FILE *input = stdin;
    const char *name = "standard input";
    int flag, result;

    setlocale(LC_CTYPE, "");
    while((flag = getopt_long(argc, argv, "h", options, NULL)) != -1) {
        if(flag == 'h') { usage(stdout); return(fflush(stdout) == EOF ? 1 : 0); }
        usage(stderr); return(2);
    }
    if(argc - optind > 1) { usage(stderr); return(2); }
    if(optind < argc && strcmp(argv[optind], "-") != 0) {
        name = argv[optind];
        input = fopen(name, "r");
        if(input == NULL) { fprintf(stderr, "shade: %s: %s\n", name, strerror(errno)); return(1); }
    }
    if(!isatty(STDOUT_FILENO)) { result = copy_stream(input); }
    else if(load(input, &doc) != 0) { result = 1; }
    else { result = browse(&doc, name); }
    if(input != stdin) { fclose(input); }
    free_document(&doc);
    return(result);
}

void handle_signal(int signal_number)
{
    interrupted = signal_number;
}

void handle_resize(int signal_number)
{
    (void)signal_number;
}

void usage(FILE *out)
{
    fprintf(out, "Usage: shade [FILE]\nBrowse a file or standard input.\n\n");
    fprintf(out, "  -h, --help  show this help\n");
    fprintf(out, "Keys: arrows/j/k scroll, space/b page, g/G start/end, / search, n next, q quit.\n");
}

int copy_stream(FILE *input)
{
    char buffer[8192];
    size_t length;

    while((length = fread(buffer, 1, sizeof(buffer), input)) != 0) {
        if(fwrite(buffer, 1, length, stdout) != length) { fprintf(stderr, "shade: output: %s\n", strerror(errno)); return(1); }
    }
    if(ferror(input) || fflush(stdout) == EOF) { fprintf(stderr, "shade: input or output error\n"); return(1); }
    return(0);
}

int load(FILE *input, struct document *doc)
{
    char *line = NULL, *clean;
    size_t capacity = 0;
    ssize_t length;
    char **next;

    while((length = getline(&line, &capacity, input)) >= 0) {
        clean = clean_line(line, (size_t)length);
        if(clean == NULL) { free(line); fprintf(stderr, "shade: out of memory\n"); return(1); }
        if(doc->count == doc->capacity) {
            size_t size = doc->capacity ? doc->capacity * 2 : 128;
            if(size < doc->capacity || size > (size_t)-1 / sizeof(*next)) { free(clean); free(line); return(1); }
            next = realloc(doc->lines, size * sizeof(*next));
            if(next == NULL) { free(clean); free(line); fprintf(stderr, "shade: out of memory\n"); return(1); }
            doc->lines = next; doc->capacity = size;
        }
        doc->lines[doc->count++] = clean;
    }
    free(line);
    if(ferror(input)) { fprintf(stderr, "shade: input: %s\n", strerror(errno)); return(1); }
    return(0);
}

char *clean_line(const char *line, size_t length)
{
    char *out;
    size_t i = 0, n = 0;
    unsigned char c;

    if(length > ((size_t)-1 - 1) / 8) { return(NULL); }
    out = malloc(length * 8 + 1);
    if(out == NULL) { return(NULL); }
    while(i < length) {
        c = (unsigned char)line[i++];
        if(c == 27 && i < length && line[i] == '[') {
            i++;
            while(i < length && !((unsigned char)line[i] >= 0x40 && (unsigned char)line[i] <= 0x7e)) { i++; }
            if(i < length) { i++; }
        }
        else if(c == '\b') { if(n > 0) { n--; } }
        else if(c == '\n' || c == '\r') { }
        else if(c == '\t') { do { out[n++] = ' '; } while(n % 8 != 0); }
        else if(c < 32 || c == 127 || c == 27) { n += (size_t)sprintf(out + n, "\\x%02X", c); }
        else { out[n++] = (char)c; }
    }
    out[n] = '\0';
    return(out);
}

void free_document(struct document *doc)
{
    size_t i;

    for(i = 0; i < doc->count; i++) { free(doc->lines[i]); }
    free(doc->lines);
}

int make_rows(struct document *doc, int width, struct row **rows, size_t *count)
{
    size_t i, pos, start, bytes, used = 0, capacity = 0;
    int columns, cells;
    wchar_t wc;
    mbstate_t state;
    struct row *next;
    const char *line;

    *rows = NULL; *count = 0;
    for(i = 0; i < doc->count; i++) {
        line = doc->lines[i]; pos = 0;
        do {
            start = pos; columns = 0; memset(&state, 0, sizeof(state));
            while(line[pos] != '\0') {
                bytes = mbrtowc(&wc, line + pos, MB_CUR_MAX, &state);
                if(bytes == (size_t)-1 || bytes == (size_t)-2) { memset(&state, 0, sizeof(state)); bytes = 1; cells = 1; }
                else { cells = wcwidth(wc); if(cells < 0) { cells = 1; } }
                if(columns + cells > width && pos > start) { break; }
                columns += cells; pos += bytes;
            }
            if(used == capacity) {
                size_t size = capacity ? capacity * 2 : 128;
                if(size < capacity || size > (size_t)-1 / sizeof(**rows)) { free(*rows); return(1); }
                next = realloc(*rows, size * sizeof(**rows));
                if(next == NULL) { free(*rows); return(1); }
                *rows = next; capacity = size;
            }
            (*rows)[used++] = (struct row){i, start, pos};
        } while(line[pos] != '\0');
    }
    *count = used;
    return(0);
}

void draw(struct document *doc, struct row *rows, size_t count, size_t top, int height, int width, const char *name, int color, const char *message)
{
    size_t i, index;
    const char *line;
    char status[512];

    fputs("\033[H\033[2J", stdout);
    for(i = 0; i < (size_t)(height - 1); i++) {
        index = top + i;
        if(index < count) {
            line = doc->lines[rows[index].line];
            if(color) { fputs(line[0] != ' ' && line[0] != '\0' ? "\033[1;35m" : "\033[94m", stdout); }
            fwrite(line + rows[index].start, 1, rows[index].end - rows[index].start, stdout);
            if(color) { fputs("\033[0m", stdout); }
        }
        fputs("\033[K\r\n", stdout);
    }
    if(color) { fputs("\033[1;35m", stdout); }
    snprintf(status, sizeof(status), "%.40s | %zu/%zu | j/k scroll  space/b page  / search  q quit%s%.80s", name, count ? top + 1 : 0, count, message[0] ? " | " : "", message);
    printf("%.*s", width > 1 ? width - 1 : 1, status);
    fputs("\033[0m\033[K", stdout);
    fflush(stdout);
}

int search(struct document *doc, struct row *rows, size_t count, size_t *top, const char *pattern)
{
    size_t i, line = *top < count ? rows[*top].line : 0;

    if(pattern[0] == '\0') { return(0); }
    for(i = line + 1; i < doc->count; i++) {
        if(strstr(doc->lines[i], pattern) != NULL) {
            for(i = *top + 1; i < count; i++) {
                if(strstr(doc->lines[rows[i].line], pattern) != NULL) { *top = i; return(1); }
            }
        }
    }
    return(0);
}

int browse(struct document *doc, const char *name)
{
    struct termios saved, raw;
    struct sigaction action = {0}, oldint, oldterm, oldhup, oldwinch;
    struct winsize size;
    struct row *rows = NULL;
    size_t count = 0, top = 0, page, oldline = 0, i;
    int tty, width, height, lastwidth = 0, color = getenv("NO_COLOR") == NULL, result = 0;
    char key, sequence[2], pattern[256] = "", message[128] = "";
    char *safe_name;
    ssize_t got;

    safe_name = clean_line(name, strlen(name));
    if(safe_name == NULL) { fprintf(stderr, "shade: out of memory\n"); return(1); }
    tty = open("/dev/tty", O_RDWR);
    if(tty < 0 || tcgetattr(tty, &saved) != 0) { fprintf(stderr, "shade: cannot open controlling terminal\n"); if(tty >= 0) { close(tty); } free(safe_name); return(1); }
    raw = saved; raw.c_lflag &= (tcflag_t)~(ICANON | ECHO); raw.c_cc[VMIN] = 1; raw.c_cc[VTIME] = 0;
    action.sa_handler = handle_signal; sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, &oldint); sigaction(SIGTERM, &action, &oldterm); sigaction(SIGHUP, &action, &oldhup);
    action.sa_handler = handle_resize; sigaction(SIGWINCH, &action, &oldwinch);
    if(tcsetattr(tty, TCSAFLUSH, &raw) != 0) { fprintf(stderr, "shade: terminal: %s\n", strerror(errno)); result = 1; goto done; }
    fputs("\033[?1049h\033[?25l", stdout);
    while(!interrupted) {
        if(ioctl(tty, TIOCGWINSZ, &size) != 0 || size.ws_col == 0 || size.ws_row < 2) { width = 80; height = 24; }
        else { width = size.ws_col; height = size.ws_row; }
        if(width != lastwidth) {
            if(top < count) { oldline = rows[top].line; }
            free(rows); rows = NULL;
            if(make_rows(doc, width, &rows, &count) != 0) { result = 1; break; }
            top = 0;
            for(i = 0; i < count && rows[i].line < oldline; i++) { top = i + 1; }
            lastwidth = width;
        }
        page = (size_t)(height - 1);
        if(top >= count && count > 0) { top = count - 1; }
        draw(doc, rows, count, top, height, width, safe_name, color, message); message[0] = '\0';
        got = read(tty, &key, 1);
        if(got < 0 && errno == EINTR) { continue; }
        if(got <= 0 || key == 'q') { break; }
        if(key == '\033') {
            struct termios timed = raw;
            timed.c_cc[VMIN] = 0; timed.c_cc[VTIME] = 1; tcsetattr(tty, TCSANOW, &timed);
            got = read(tty, sequence, 2); tcsetattr(tty, TCSANOW, &raw);
            if(got == 2 && sequence[0] == '[') { if(sequence[1] == 'A') { key = 'k'; } if(sequence[1] == 'B') { key = 'j'; } }
        }
        if(key == 'j' || key == '\n' || key == '\r') { if(top + 1 < count) { top++; } }
        else if(key == 'k') { if(top > 0) { top--; } }
        else if(key == ' ' || key == 'f') { if(count > 0) { top = top + page < count ? top + page : count - 1; } }
        else if(key == 'b') { top = top > page ? top - page : 0; }
        else if(key == 'g') { top = 0; }
        else if(key == 'G') { top = count > page ? count - page : 0; }
        else if(key == '/') {
            size_t length = 0;
            fputs("\r\033[K/", stdout); fflush(stdout);
            while(read(tty, &key, 1) == 1 && key != '\n' && key != '\r' && key != 27) {
                if((key == 127 || key == '\b') && length > 0) { length--; fputs("\b \b", stdout); }
                else if((unsigned char)key >= 32 && (unsigned char)key < 127 && length < sizeof(pattern) - 1) { pattern[length++] = key; putchar(key); }
                fflush(stdout);
            }
            pattern[length] = '\0';
            if(key != 27 && length && !search(doc, rows, count, &top, pattern)) { snprintf(message, sizeof(message), "Pattern not found"); }
        }
        else if(key == 'n' && !search(doc, rows, count, &top, pattern)) { snprintf(message, sizeof(message), "Pattern not found"); }
    }
    fputs("\033[0m\033[?25h\033[?1049l", stdout); fflush(stdout);
    tcsetattr(tty, TCSAFLUSH, &saved);
    free(rows);
    if(interrupted) { result = 128 + interrupted; }
done:
    sigaction(SIGINT, &oldint, NULL); sigaction(SIGTERM, &oldterm, NULL); sigaction(SIGHUP, &oldhup, NULL); sigaction(SIGWINCH, &oldwinch, NULL);
    close(tty);
    free(safe_name);
    return(result);
}
