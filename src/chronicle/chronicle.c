#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <ftw.h>
#include <getopt.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

struct entry {
    char *path;
    struct timespec modified;
};

struct timeline {
    struct entry *entries;
    size_t count;
    size_t capacity;
    time_t since;
    int filter;
    int failed;
};

struct timeline timeline = {0};
void usage(FILE *out);
int visit(const char *path, const struct stat *info, int type, struct FTW *location);
int compare_entries(const void *left, const void *right);
void print_safe(FILE *out, const char *text);
void print_timestamp(struct timespec value);

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"since", required_argument, NULL, 's'},
        {"reverse", no_argument, NULL, 'r'},
        {"zero", no_argument, NULL, '0'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    char *end;
    intmax_t number;
    int option, reverse = 0, zero = 0, walk_result;
    size_t i, index;
    const char *path;

    while((option = getopt_long(argc, argv, "s:r0h", options, NULL)) != -1) {
        if(option == 'h') { usage(stdout); return(fflush(stdout) == EOF ? 1 : 0); }
        if(option == 'r') { reverse = 1; continue; }
        if(option == '0') { zero = 1; continue; }
        if(option != 's') { usage(stderr); return(2); }
        errno = 0; number = strtoimax(optarg, &end, 10);
        if(errno || end == optarg || *end || (intmax_t)(time_t)number != number) { fprintf(stderr, "chronicle: invalid timestamp\n"); return(2); }
        timeline.since = (time_t)number; timeline.filter = 1;
    }
    if(argc - optind > 1) { usage(stderr); return(2); }
    path = optind == argc ? "." : argv[optind];
    walk_result = nftw(path, visit, 32, FTW_PHYS);
    if(walk_result < 0) { fprintf(stderr, "chronicle: traversal: %s\n", strerror(errno)); timeline.failed = 1; }
    if(timeline.count > 1) { qsort(timeline.entries, timeline.count, sizeof(*timeline.entries), compare_entries); }
    for(i = 0; i < timeline.count; i++) {
        index = reverse ? timeline.count - i - 1 : i;
        if(zero) { fwrite(timeline.entries[index].path, 1, strlen(timeline.entries[index].path), stdout); putchar('\0'); }
        else { print_timestamp(timeline.entries[index].modified); putchar(' '); print_safe(stdout, timeline.entries[index].path); putchar('\n'); }
    }
    for(i = 0; i < timeline.count; i++) { free(timeline.entries[i].path); }
    free(timeline.entries);
    if(fflush(stdout) == EOF) { fprintf(stderr, "chronicle: output: %s\n", strerror(errno)); timeline.failed = 1; }
    return(timeline.failed ? 1 : 0);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: chronicle [OPTION]... [PATH]\nList paths by modification time, oldest first.\n\n");
    fprintf(out, "  -s, --since SECONDS  include timestamps at or after Unix time SECONDS\n");
    fprintf(out, "  -r, --reverse        newest first\n");
    fprintf(out, "  -0, --zero           output NUL-terminated paths without timestamps\n");
    fprintf(out, "  -h, --help           show this help\n");
}

int visit(const char *path, const struct stat *info, int type, struct FTW *location)
{
    struct entry *next;
    char *copy;
    size_t size;

    (void)location;
    if(type == FTW_DNR || type == FTW_NS) { fprintf(stderr, "chronicle: cannot inspect "); print_safe(stderr, path); fprintf(stderr, "\n"); timeline.failed = 1; return(0); }
    if(timeline.filter && info->st_mtim.tv_sec < timeline.since) { return(0); }
    if(timeline.count == timeline.capacity) {
        size = timeline.capacity ? timeline.capacity * 2 : 128;
        if(size < timeline.capacity || size > SIZE_MAX / sizeof(*next)) { timeline.failed = 1; return(1); }
        next = realloc(timeline.entries, size * sizeof(*next));
        if(next == NULL) { fprintf(stderr, "chronicle: out of memory\n"); timeline.failed = 1; return(1); }
        timeline.entries = next; timeline.capacity = size;
    }
    copy = strdup(path);
    if(copy == NULL) { fprintf(stderr, "chronicle: out of memory\n"); timeline.failed = 1; return(1); }
    timeline.entries[timeline.count].path = copy;
    timeline.entries[timeline.count].modified = info->st_mtim;
    timeline.count++;
    return(0);
}

int compare_entries(const void *left, const void *right)
{
    const struct entry *a = left, *b = right;

    if(a->modified.tv_sec != b->modified.tv_sec) { return(a->modified.tv_sec < b->modified.tv_sec ? -1 : 1); }
    if(a->modified.tv_nsec != b->modified.tv_nsec) { return(a->modified.tv_nsec < b->modified.tv_nsec ? -1 : 1); }
    return(strcmp(a->path, b->path));
}

void print_timestamp(struct timespec value)
{
    intmax_t seconds = (intmax_t)value.tv_sec;

    if(seconds < 0 && value.tv_nsec != 0) {
        printf("-%" PRIuMAX ".%09ld", (uintmax_t)(-(seconds + 1)), 1000000000L - value.tv_nsec);
    }
    else { printf("%" PRIdMAX ".%09ld", seconds, value.tv_nsec); }
}

void print_safe(FILE *out, const char *text)
{
    const unsigned char *p = (const unsigned char *)text;

    while(*p) {
        if(*p < 32 || *p >= 127 || *p == '\\') { fprintf(out, "\\x%02X", *p); }
        else { fputc(*p, out); }
        p++;
    }
}
