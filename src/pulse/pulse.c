#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

struct process {
    unsigned long pid;
    uintmax_t rss;
    char state;
    char name[256];
    uintmax_t ticks;
    uintmax_t started;
    double cpu;
};

struct sample {
    uintmax_t total;
    uintmax_t idle;
    uintmax_t memory;
    uintmax_t available;
    uintmax_t swap;
    uintmax_t swap_free;
    double uptime;
    double load[3];
    double psi[3];
};

struct history {
    double cpu[120];
    double memory[120];
    size_t count;
};

volatile sig_atomic_t caught = 0;
void handle_signal(int number);
int live(unsigned long limit, unsigned int interval);
int read_sample(struct sample *sample);
int collect_processes(struct process **items, size_t *count);
int process_ticks(struct process *process);
int compare_pid(const void *left, const void *right);
int compare_cpu(const void *left, const void *right);
void draw_dashboard(const struct sample *sample, const struct history *history, struct process *items, size_t count, size_t offset, unsigned long limit, int sort_cpu, int paused, int width, int height, int color);
void draw_line(int row, int width, const char *color, const char *text);
void graph(char *output, size_t capacity, const double *values, size_t count, int width);
void history_add(struct history *history, double cpu, double memory);
void usage(FILE *out);
int snapshot(unsigned long limit);
int system_info(void);
void pressure(const char *name);
int processes(unsigned long limit);
int read_process(const char *pid, struct process *process);
int compare_process(const void *left, const void *right);
void print_name(const char *name);

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"count", required_argument, NULL, 'n'},
        {"help", no_argument, NULL, 'h'},
        {"interval", required_argument, NULL, 'i'},
        {"once", no_argument, NULL, '1'},
        {NULL, 0, NULL, 0}
    };
    unsigned long limit = 10;
    char *end;
    int option;
    int result;
    int once = 0, count_set = 0;
    unsigned int interval = 1000;
    unsigned long parsed;

    while((option = getopt_long(argc, argv, "n:hi:1", options, NULL)) != -1) {
        if(option == 'h') { usage(stdout); return(fflush(stdout) == EOF ? 1 : 0); }
        if(option == '1') { once = 1; continue; }
        if(option != 'n' && option != 'i') { usage(stderr); return(2); }
        if(optarg[0] == '\0' || !isdigit((unsigned char)optarg[0])) {
            fprintf(stderr, "pulse: invalid %s: %s\n", option == 'i' ? "interval" : "count", optarg);
            return(2);
        }
        errno = 0;
        parsed = strtoul(optarg, &end, 10);
        if(errno != 0 || *end != '\0') {
            fprintf(stderr, "pulse: invalid %s: %s\n", option == 'i' ? "interval" : "count", optarg);
            return(2);
        }
        if(option == 'i') {
            if(parsed < 100 || parsed > 60000) { fprintf(stderr, "pulse: interval must be 100 to 60000 milliseconds\n"); return(2); }
            interval = (unsigned int)parsed;
        }
        else { limit = parsed; count_set = 1; }
    }
    if(optind != argc) { usage(stderr); return(2); }
    if(!once && isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) { result = live(count_set ? limit : ULONG_MAX, interval); }
    else { result = snapshot(limit); }
    if(fflush(stdout) == EOF) { fprintf(stderr, "pulse: output: %s\n", strerror(errno)); return(1); }
    return(result);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: pulse [OPTION]...\n");
    fprintf(out, "Show a live Linux dashboard, or a snapshot when redirected.\n\n");
    fprintf(out, "  -n, --count N     limit processes (snapshot default: 10)\n");
    fprintf(out, "  -i, --interval MS  refresh interval in milliseconds (100-60000, default: 1000)\n");
    fprintf(out, "  -1, --once         print a plain snapshot\n");
    fprintf(out, "  keys: q quit, j/k or arrows scroll, c/m sort, space pause\n");
    fprintf(out, "  -h, --help     show this help\n");
}

int snapshot(unsigned long limit)
{
    int failed = system_info();

    pressure("cpu");
    pressure("memory");
    pressure("io");
    if(processes(limit) != 0) { failed = 1; }
    return(failed);
}

int system_info(void)
{
    FILE *file;
    char line[512];
    double uptime;
    unsigned long long user, nice, system, idle, wait, irq, softirq, steal;
    unsigned long long total, inactive;
    uintmax_t memory = 0, available = 0;
    int have_total = 0, have_available = 0;
    int failed = 0;

    file = fopen("/proc/uptime", "r");
    if(file == NULL || fscanf(file, "%lf", &uptime) != 1) {
        fprintf(stderr, "pulse: cannot read /proc/uptime\n"); failed = 1;
    }
    else { printf("Uptime: %.0f seconds\n", uptime); }
    if(file != NULL) { fclose(file); }
    file = fopen("/proc/stat", "r");
    if(file == NULL || fgets(line, sizeof(line), file) == NULL ||
       sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &user, &nice, &system, &idle, &wait, &irq, &softirq, &steal) != 8) {
        fprintf(stderr, "pulse: cannot read /proc/stat\n"); failed = 1;
    }
    else {
        total = user + nice + system + idle + wait + irq + softirq + steal;
        inactive = idle + wait;
        printf("CPU busy since boot: %.1f%%\n", total ? 100.0 * (double)(total - inactive) / (double)total : 0.0);
    }
    if(file != NULL) { fclose(file); }
    file = fopen("/proc/meminfo", "r");
    if(file != NULL) {
        while(fgets(line, sizeof(line), file) != NULL) {
            if(sscanf(line, "MemTotal: %" SCNuMAX " kB", &memory) == 1) { have_total = 1; }
            if(sscanf(line, "MemAvailable: %" SCNuMAX " kB", &available) == 1) { have_available = 1; }
        }
        if(ferror(file)) { have_total = 0; }
        fclose(file);
    }
    if(!have_total || !have_available || available > memory) {
        fprintf(stderr, "pulse: cannot read /proc/meminfo\n"); failed = 1;
    }
    else { printf("Memory: %" PRIuMAX " / %" PRIuMAX " KiB used (estimated)\n", memory - available, memory); }
    return(failed);
}

void pressure(const char *name)
{
    char path[64], line[256];
    double avg;
    FILE *file;

    snprintf(path, sizeof(path), "/proc/pressure/%s", name);
    file = fopen(path, "r");
    if(file != NULL && fgets(line, sizeof(line), file) != NULL && sscanf(line, "some avg10=%lf", &avg) == 1) {
        printf("Pressure %s (some, 10s): %.2f%%\n", name, avg);
    }
    else { printf("Pressure %s (some, 10s): unavailable\n", name); }
    if(file != NULL) { fclose(file); }
}

int processes(unsigned long limit)
{
    DIR *dir;
    struct dirent *entry;
    struct process process, *items = NULL, *next;
    size_t count = 0, capacity = 0, i;
    int failed = 0;

    if(limit == 0) { return(0); }
    dir = opendir("/proc");
    if(dir == NULL) { fprintf(stderr, "pulse: /proc: %s\n", strerror(errno)); return(1); }
    for(;;) {
        errno = 0;
        entry = readdir(dir);
        if(entry == NULL) { if(errno != 0) { fprintf(stderr, "pulse: /proc: %s\n", strerror(errno)); failed = 1; } break; }
        if(!isdigit((unsigned char)entry->d_name[0]) || read_process(entry->d_name, &process) != 0) { continue; }
        if(count == capacity) {
            size_t size = capacity ? capacity * 2 : 128;
            if(size < capacity || size > SIZE_MAX / sizeof(*items)) { fprintf(stderr, "pulse: too many processes\n"); failed = 1; break; }
            next = realloc(items, size * sizeof(*items));
            if(next == NULL) { fprintf(stderr, "pulse: memory: %s\n", strerror(errno)); failed = 1; break; }
            items = next; capacity = size;
        }
        items[count++] = process;
    }
    closedir(dir);
    if(count > 1) { qsort(items, count, sizeof(*items), compare_process); }
    printf("\n  PID S      RSS KiB NAME\n");
    for(i = 0; i < count && i < limit; i++) {
        printf("%5lu %c %12" PRIuMAX " ", items[i].pid, items[i].state, items[i].rss);
        print_name(items[i].name);
        putchar('\n');
    }
    free(items);
    return(failed);
}

int read_process(const char *pid, struct process *process)
{
    char path[512], line[512], *end;
    FILE *file;
    int have_name = 0, have_state = 0;

    errno = 0;
    process->pid = strtoul(pid, &end, 10);
    if(errno != 0 || *end != '\0') { return(1); }
    snprintf(path, sizeof(path), "/proc/%s/status", pid);
    file = fopen(path, "r");
    if(file == NULL) { return(1); }
    process->rss = 0;
    while(fgets(line, sizeof(line), file) != NULL) {
        if(strncmp(line, "Name:\t", 6) == 0) {
            line[strcspn(line, "\n")] = '\0';
            snprintf(process->name, sizeof(process->name), "%.255s", line + 6);
            have_name = 1;
        }
        if(sscanf(line, "State: %c", &process->state) == 1) { have_state = 1; }
        sscanf(line, "VmRSS: %" SCNuMAX " kB", &process->rss);
    }
    if(ferror(file)) { have_name = 0; }
    fclose(file);
    return(!have_name || !have_state);
}

int compare_process(const void *left, const void *right)
{
    const struct process *a = left, *b = right;

    if(a->rss != b->rss) { return(a->rss < b->rss ? 1 : -1); }
    return(a->pid > b->pid ? 1 : a->pid < b->pid ? -1 : 0);
}

void print_name(const char *name)
{
    const unsigned char *p = (const unsigned char *)name;

    while(*p != '\0') {
        if(*p < 32 || *p >= 127 || *p == '\\') { printf("\\x%02X", *p); }
        else { putchar(*p); }
        p++;
    }
}

void handle_signal(int number)
{
    caught = number;
}

int read_sample(struct sample *sample)
{
    FILE *file;
    char line[512], path[64];
    unsigned long long u, n, s, idle, wait, irq, soft, steal;
    const char *names[] = {"cpu", "memory", "io"};
    int total_found = 0, available_found = 0, i;

    memset(sample, 0, sizeof(*sample));
    file = fopen("/proc/stat", "r");
    if(file == NULL) { return(1); }
    if(fgets(line, sizeof(line), file) == NULL || sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &idle, &wait, &irq, &soft, &steal) != 8) { fclose(file); return(1); }
    fclose(file);
    sample->total = u + n + s + idle + wait + irq + soft + steal;
    sample->idle = idle + wait;
    file = fopen("/proc/meminfo", "r");
    if(file == NULL) { return(1); }
    while(fgets(line, sizeof(line), file) != NULL) {
        if(sscanf(line, "MemTotal: %" SCNuMAX, &sample->memory) == 1) { total_found = 1; }
        if(sscanf(line, "MemAvailable: %" SCNuMAX, &sample->available) == 1) { available_found = 1; }
        sscanf(line, "SwapTotal: %" SCNuMAX, &sample->swap);
        sscanf(line, "SwapFree: %" SCNuMAX, &sample->swap_free);
    }
    if(ferror(file)) { total_found = 0; }
    fclose(file);
    if(!total_found || !available_found || sample->available > sample->memory || sample->swap_free > sample->swap) { return(1); }
    file = fopen("/proc/uptime", "r");
    if(file == NULL) { return(1); }
    if(fscanf(file, "%lf", &sample->uptime) != 1) { fclose(file); return(1); }
    fclose(file);
    file = fopen("/proc/loadavg", "r");
    if(file == NULL) { return(1); }
    if(fscanf(file, "%lf %lf %lf", &sample->load[0], &sample->load[1], &sample->load[2]) != 3) { fclose(file); return(1); }
    fclose(file);
    for(i = 0; i < 3; i++) {
        sample->psi[i] = -1;
        snprintf(path, sizeof(path), "/proc/pressure/%s", names[i]);
        file = fopen(path, "r");
        if(file != NULL) {
            if(fgets(line, sizeof(line), file) != NULL) { sscanf(line, "some avg10=%lf", &sample->psi[i]); }
            fclose(file);
        }
    }
    return(0);
}

int process_ticks(struct process *process)
{
    char path[128], *line = NULL, *p, *token, *save, *end;
    size_t length = 0;
    FILE *file;
    int field = 3, found = 0;
    uintmax_t user = 0, system = 0;

    snprintf(path, sizeof(path), "/proc/%lu/stat", process->pid);
    file = fopen(path, "r");
    if(file == NULL) { return(1); }
    if(getline(&line, &length, file) < 0) { free(line); fclose(file); return(1); }
    fclose(file);
    p = strrchr(line, ')');
    if(p != NULL) {
        token = strtok_r(p + 1, " ", &save);
        while(token != NULL) {
            if(field == 14 || field == 15 || field == 22) {
                uintmax_t value;
                errno = 0; value = strtoumax(token, &end, 10);
                if(errno != 0 || (*end != '\0' && *end != '\n')) { break; }
                if(field == 14) { user = value; }
                if(field == 15) { system = value; }
                if(field == 22) { process->started = value; found = 1; break; }
            }
            field++; token = strtok_r(NULL, " ", &save);
        }
    }
    process->ticks = user + system;
    free(line);
    return(!found);
}

int collect_processes(struct process **items, size_t *count)
{
    DIR *dir;
    struct dirent *entry;
    struct process process, *next;
    size_t capacity = 0;
    int failed = 0;

    *items = NULL; *count = 0;
    dir = opendir("/proc");
    if(dir == NULL) { return(1); }
    for(;;) {
        errno = 0; entry = readdir(dir);
        if(entry == NULL) { if(errno != 0) { failed = 1; } break; }
        if(!isdigit((unsigned char)entry->d_name[0])) { continue; }
        memset(&process, 0, sizeof(process));
        if(read_process(entry->d_name, &process) != 0 || process_ticks(&process) != 0) { continue; }
        if(*count == capacity) {
            size_t size = capacity ? capacity * 2 : 128;
            if(size < capacity || size > SIZE_MAX / sizeof(**items)) { failed = 1; break; }
            next = realloc(*items, size * sizeof(**items));
            if(next == NULL) { failed = 1; break; }
            *items = next; capacity = size;
        }
        (*items)[(*count)++] = process;
    }
    closedir(dir);
    if(failed) { free(*items); *items = NULL; *count = 0; }
    return(failed);
}

int compare_pid(const void *left, const void *right)
{
    const struct process *a = left, *b = right;

    return(a->pid > b->pid ? 1 : a->pid < b->pid ? -1 : 0);
}

int compare_cpu(const void *left, const void *right)
{
    const struct process *a = left, *b = right;

    if(a->cpu != b->cpu) { return(a->cpu < b->cpu ? 1 : -1); }
    return(compare_pid(left, right));
}

void history_add(struct history *history, double cpu, double memory)
{
    if(history->count == 120) {
        memmove(history->cpu, history->cpu + 1, 119 * sizeof(double));
        memmove(history->memory, history->memory + 1, 119 * sizeof(double));
        history->count--;
    }
    history->cpu[history->count] = cpu;
    history->memory[history->count] = memory;
    history->count++;
}

void graph(char *output, size_t capacity, const double *values, size_t count, int width)
{
    const char *levels = ".:-=+*#%@";
    size_t i, start, length;
    int level;

    if(width < 1) { output[0] = '\0'; return; }
    length = count < (size_t)width ? count : (size_t)width;
    if(length >= capacity) { length = capacity - 1; }
    start = count - length;
    for(i = 0; i < length; i++) {
        level = (int)(values[start + i] * 8.0 / 100.0);
        if(level < 0) { level = 0; }
        if(level > 8) { level = 8; }
        output[i] = levels[level];
    }
    output[length] = '\0';
}

void draw_line(int row, int width, const char *color, const char *text)
{
    printf("\033[%d;1H%s%.*s\033[0m\033[K", row, color, width > 1 ? width - 1 : 0, text);
}

void draw_dashboard(const struct sample *sample, const struct history *history, struct process *items, size_t count, size_t offset, unsigned long limit, int sort_cpu, int paused, int width, int height, int color)
{
    const char *purple = color ? "\033[1;35m" : "";
    const char *blue = color ? "\033[94m" : "";
    const char *mint = color ? "\033[96m" : "";
    char line[1024], plot[256], name[256], psi[3][32];
    size_t i, j, pos, displayed;
    int row, chart_width, level, k, chart_rows, process_row;
    size_t start;
    char cpu_chart[121], memory_chart[121];
    double memory = sample->memory ? 100.0 * (double)(sample->memory - sample->available) / (double)sample->memory : 0;

    fputs("\033[H\033[2J", stdout);
    if(width < 40 || height < 12) { draw_line(1, width, purple, "PULSE | enlarge terminal (min 40x12) | q quit"); fflush(stdout); return; }
    snprintf(line, sizeof(line), " PULSE // SYSTEM MONITOR  %s", paused ? "[PAUSED]" : "[LIVE]");
    draw_line(1, width, purple, line);
    snprintf(line, sizeof(line), " Uptime %.0fs   Load %.2f  %.2f  %.2f", sample->uptime, sample->load[0], sample->load[1], sample->load[2]);
    draw_line(2, width, blue, line);
    draw_line(3, width, purple, " HISTORY // CPU and MEMORY  (oldest -> newest)");
    graph(plot, sizeof(plot), history->cpu, history->count, width - 18);
    if(history->count) { snprintf(line, sizeof(line), " CPU  %6.1f%%  |%s", history->cpu[history->count - 1], plot); }
    else { snprintf(line, sizeof(line), " CPU  sampling... |%s", plot); }
    draw_line(4, width, mint, line);
    graph(plot, sizeof(plot), history->memory, history->count, width - 18);
    snprintf(line, sizeof(line), " MEM  %6.1f%%  |%s", memory, plot);
    draw_line(5, width, blue, line);
    snprintf(line, sizeof(line), " RAM %.1f / %.1f GiB   SWAP %.1f / %.1f GiB", (double)(sample->memory - sample->available) / 1048576.0, (double)sample->memory / 1048576.0, (double)(sample->swap - sample->swap_free) / 1048576.0, (double)sample->swap / 1048576.0);
    draw_line(6, width, blue, line);
    for(i = 0; i < 3; i++) {
        if(sample->psi[i] < 0) { snprintf(psi[i], sizeof(psi[i]), "n/a"); }
        else { snprintf(psi[i], sizeof(psi[i]), "%.2f%%", sample->psi[i]); }
    }
    snprintf(line, sizeof(line), " Pressure (10s): CPU %s  MEM %s  IO %s", psi[0], psi[1], psi[2]);
    draw_line(7, width, blue, line);
    chart_rows = height >= 19 ? 4 : 0;
    chart_width = (width - 15) / 2;
    if(chart_width > 120) { chart_width = 120; }
    for(row = 0; row < chart_rows; row++) {
        level = (4 - row) * 25;
        memset(cpu_chart, ' ', (size_t)chart_width);
        memset(memory_chart, ' ', (size_t)chart_width);
        cpu_chart[chart_width] = '\0'; memory_chart[chart_width] = '\0';
        start = history->count > (size_t)chart_width ? history->count - (size_t)chart_width : 0;
        for(i = start, k = chart_width - (int)(history->count - start); i < history->count; i++, k++) {
            if(history->cpu[i] >= level - 24) { cpu_chart[k] = '#'; }
            if(history->memory[i] >= level - 24) { memory_chart[k] = '#'; }
        }
        snprintf(line, sizeof(line), " %3d |%s| %s|", level, cpu_chart, memory_chart);
        draw_line(8 + row, width, mint, line);
    }
    process_row = 9 + chart_rows;
    snprintf(line, sizeof(line), " PROCESSES %zu   sort: %s   offset: %zu", count, sort_cpu ? "CPU" : "MEMORY", offset);
    draw_line(process_row, width, purple, line);
    draw_line(process_row + 1, width, purple, "     PID S    CPU%      RSS MiB  NAME");
    displayed = count;
    if(limit < displayed) { displayed = (size_t)limit; }
    for(row = process_row + 2, i = offset; row < height && i < displayed; row++, i++) {
        pos = 0;
        for(j = 0; items[i].name[j] && pos + 4 < sizeof(name); j++) {
            unsigned char c = (unsigned char)items[i].name[j];
            if(c < 32 || c >= 127 || c == '\\') { pos += (size_t)snprintf(name + pos, sizeof(name) - pos, "\\x%02X", c); }
            else { name[pos++] = (char)c; }
        }
        name[pos] = '\0';
        snprintf(line, sizeof(line), " %7lu %c %7.1f %12.1f  %s", items[i].pid, items[i].state, items[i].cpu, (double)items[i].rss / 1024.0, name);
        draw_line(row, width, blue, line);
    }
    draw_line(height, width, purple, " q quit | j/k arrows scroll | c CPU | m memory | space pause");
    fflush(stdout);
}

int live(unsigned long limit, unsigned int interval)
{
    struct termios saved, raw;
    struct sigaction action = {0}, old[6];
    int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGWINCH, SIGTSTP, SIGPIPE};
    struct sample sample = {0}, previous_sample = {0};
    struct history history = {0};
    struct process *items = NULL, *previous = NULL, *match;
    size_t count = 0, previous_count = 0, offset = 0, i, shown = 0;
    struct timespec now, previous_time = {0}, next_time;
    struct winsize size;
    fd_set inputs;
    struct timeval timeout;
    double elapsed, cpu, memory, wait;
    long ticks = sysconf(_SC_CLK_TCK);
    int width, height, sort_cpu = 1, paused = 0, have_previous = 0;
    int result = 0, refresh = 1, escape = 0, received, signal_number;
    char key;

    if(ticks <= 0 || tcgetattr(STDIN_FILENO, &saved) != 0) { fprintf(stderr, "pulse: cannot initialize terminal\n"); return(1); }
    raw = saved;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    raw.c_cc[VMIN] = 1; raw.c_cc[VTIME] = 0;
    action.sa_handler = handle_signal; sigemptyset(&action.sa_mask);
    for(i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) { sigaction(signals[i], &action, &old[i]); }
    if(tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) { result = 1; goto cleanup; }
    fputs("\033[?1049h\033[?25l", stdout);
    clock_gettime(CLOCK_MONOTONIC, &next_time);
    while(!result) {
        if(caught) {
            signal_number = caught; caught = 0;
            if(signal_number == SIGWINCH) { refresh = 1; }
            else if(signal_number == SIGTSTP) {
                fputs("\033[0m\033[?25h\033[?1049l", stdout); fflush(stdout);
                tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
                sigaction(SIGTSTP, &old[4], NULL); raise(SIGTSTP);
                sigaction(SIGTSTP, &action, NULL);
                if(tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) { result = 1; break; }
                fputs("\033[?1049h\033[?25l", stdout);
                have_previous = 0; refresh = 1;
                clock_gettime(CLOCK_MONOTONIC, &next_time);
            }
            else { result = 128 + signal_number; break; }
        }
        if(clock_gettime(CLOCK_MONOTONIC, &now) != 0) { result = 1; break; }
        if(!paused && (now.tv_sec > next_time.tv_sec || (now.tv_sec == next_time.tv_sec && now.tv_nsec >= next_time.tv_nsec))) {
            struct process *new_items = NULL;
            size_t new_count = 0;
            if(read_sample(&sample) != 0 || collect_processes(&new_items, &new_count) != 0) { result = 1; break; }
            elapsed = (double)(now.tv_sec - previous_time.tv_sec) + (double)(now.tv_nsec - previous_time.tv_nsec) / 1000000000.0;
            if(have_previous && elapsed > 0) {
                for(i = 0; i < new_count; i++) {
                    match = previous_count ? bsearch(&new_items[i], previous, previous_count, sizeof(*previous), compare_pid) : NULL;
                    if(match != NULL && match->started == new_items[i].started && new_items[i].ticks >= match->ticks) {
                        new_items[i].cpu = 100.0 * (double)(new_items[i].ticks - match->ticks) / (double)ticks / elapsed;
                    }
                }
                if(sample.total > previous_sample.total && sample.idle >= previous_sample.idle && sample.idle - previous_sample.idle <= sample.total - previous_sample.total) {
                    cpu = 100.0 * (double)((sample.total - previous_sample.total) - (sample.idle - previous_sample.idle)) / (double)(sample.total - previous_sample.total);
                    memory = sample.memory ? 100.0 * (double)(sample.memory - sample.available) / (double)sample.memory : 0;
                    history_add(&history, cpu, memory);
                }
            }
            free(previous); previous = NULL; previous_count = new_count;
            if(new_count > 0) {
                previous = malloc(new_count * sizeof(*previous));
                if(previous == NULL) { free(new_items); result = 1; break; }
                memcpy(previous, new_items, new_count * sizeof(*previous));
                if(new_count > 1) { qsort(previous, new_count, sizeof(*previous), compare_pid); }
            }
            free(items); items = new_items; count = new_count;
            previous_sample = sample; previous_time = now; have_previous = 1;
            next_time = now; next_time.tv_sec += interval / 1000; next_time.tv_nsec += (long)(interval % 1000) * 1000000L;
            if(next_time.tv_nsec >= 1000000000L) { next_time.tv_sec++; next_time.tv_nsec -= 1000000000L; }
            refresh = 1;
        }
        if(refresh) {
            if(count > 1) { qsort(items, count, sizeof(*items), sort_cpu ? compare_cpu : compare_process); }
            shown = count; if(limit < shown) { shown = (size_t)limit; }
            if(offset >= shown) { offset = shown ? shown - 1 : 0; }
            if(ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) != 0 || size.ws_col == 0 || size.ws_row == 0) { width = 80; height = 24; }
            else { width = size.ws_col; height = size.ws_row; }
            draw_dashboard(&sample, &history, items, count, offset, limit, sort_cpu, paused, width, height, getenv("NO_COLOR") == NULL);
            if(ferror(stdout)) { result = 1; break; }
            refresh = 0;
        }
        if(paused) { timeout.tv_sec = 1; timeout.tv_usec = 0; }
        else {
            clock_gettime(CLOCK_MONOTONIC, &now);
            wait = (double)(next_time.tv_sec - now.tv_sec) + (double)(next_time.tv_nsec - now.tv_nsec) / 1000000000.0;
            if(wait < 0) { wait = 0; }
            timeout.tv_sec = (long)wait; timeout.tv_usec = (long)((wait - timeout.tv_sec) * 1000000.0);
        }
        FD_ZERO(&inputs); FD_SET(STDIN_FILENO, &inputs);
        received = select(STDIN_FILENO + 1, &inputs, NULL, NULL, &timeout);
        if(received < 0) { if(errno == EINTR) { continue; } result = 1; break; }
        if(received == 0) { continue; }
        if(read(STDIN_FILENO, &key, 1) != 1) { result = 1; break; }
        if(escape == 1) { escape = key == '[' ? 2 : 0; continue; }
        if(escape == 2) { escape = 0; if(key == 'A') { key = 'k'; } else if(key == 'B') { key = 'j'; } else { continue; } }
        else if(key == '\033') { escape = 1; continue; }
        if(key == 'q') { break; }
        if(key == 'j' && offset + 1 < shown) { offset++; }
        else if(key == 'k' && offset > 0) { offset--; }
        else if(key == 'g') { offset = 0; }
        else if(key == 'G' && shown) { offset = shown - 1; }
        else if(key == 'c') { sort_cpu = 1; offset = 0; }
        else if(key == 'm') { sort_cpu = 0; offset = 0; }
        else if(key == ' ') {
            paused = !paused;
            if(!paused) { have_previous = 0; clock_gettime(CLOCK_MONOTONIC, &next_time); }
        }
        refresh = 1;
    }
    fputs("\033[0m\033[?25h\033[?1049l", stdout); fflush(stdout);
    if(tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved) != 0) { result = 1; }
cleanup:
    for(i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) { sigaction(signals[i], &old[i], NULL); }
    free(items); free(previous);
    if(result == 1) { fprintf(stderr, "pulse: dashboard failed: %s\n", strerror(errno)); }
    return(result);
}
