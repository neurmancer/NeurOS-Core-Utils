#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <getopt.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

struct totals {
    uintmax_t same;
    uintmax_t different;
    uintmax_t errors;
    int quiet;
};

void usage(FILE *out);
int compare(const char *left, const char *right, struct totals *totals);
int compare_files(const char *left, const char *right);
int compare_links(const char *left, const char *right);
int compare_directories(const char *left, const char *right, struct totals *totals);
char *join(const char *directory, const char *name);
char *link_target(const char *path);
void report(const char *kind, const char *left, const char *right);
void print_safe(FILE *out, const char *text);

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"quiet", no_argument, NULL, 'q'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    struct totals totals = {0};
    int option;

    while((option = getopt_long(argc, argv, "qh", options, NULL)) != -1) {
        if(option == 'h') { usage(stdout); return(fflush(stdout) == EOF ? 2 : 0); }
        if(option == 'q') { totals.quiet = 1; }
        else { usage(stderr); return(2); }
    }
    if(argc - optind != 2) { usage(stderr); return(2); }
    compare(argv[optind], argv[optind + 1], &totals);
    if(!totals.quiet) { printf("Summary: %" PRIuMAX " equal, %" PRIuMAX " different, %" PRIuMAX " errors\n", totals.same, totals.different, totals.errors); }
    if(fflush(stdout) == EOF) { fprintf(stderr, "diffuse: output: %s\n", strerror(errno)); return(2); }
    return(totals.errors ? 2 : totals.different ? 1 : 0);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: diffuse [-q] LEFT RIGHT\nCompare files or directory trees without following symbolic links.\n\n");
    fprintf(out, "  -q, --quiet  report only errors; use exit status for differences\n");
    fprintf(out, "  -h, --help   show this help\n");
}

int compare(const char *left, const char *right, struct totals *totals)
{
    struct stat a, b;
    int result;

    if(lstat(left, &a) != 0) { fprintf(stderr, "diffuse: "); print_safe(stderr, left); fprintf(stderr, ": %s\n", strerror(errno)); totals->errors++; return(2); }
    if(lstat(right, &b) != 0) { fprintf(stderr, "diffuse: "); print_safe(stderr, right); fprintf(stderr, ": %s\n", strerror(errno)); totals->errors++; return(2); }
    if((a.st_mode & S_IFMT) != (b.st_mode & S_IFMT)) { result = 1; }
    else if(S_ISDIR(a.st_mode)) { return(compare_directories(left, right, totals)); }
    else if(S_ISREG(a.st_mode)) { result = compare_files(left, right); }
    else if(S_ISLNK(a.st_mode)) { result = compare_links(left, right); }
    else { result = (S_ISCHR(a.st_mode) || S_ISBLK(a.st_mode)) && a.st_rdev != b.st_rdev ? 1 : 0; }
    if(result == 2) { totals->errors++; }
    else if(result == 1) { totals->different++; if(!totals->quiet) { report("different", left, right); } }
    else { totals->same++; }
    return(result);
}

int compare_files(const char *left, const char *right)
{
    FILE *a, *b;
    unsigned char x[16384], y[16384];
    size_t na, nb;
    int result = 0;

    a = fopen(left, "rb");
    if(a == NULL) { fprintf(stderr, "diffuse: "); print_safe(stderr, left); fprintf(stderr, ": %s\n", strerror(errno)); return(2); }
    b = fopen(right, "rb");
    if(b == NULL) { fprintf(stderr, "diffuse: "); print_safe(stderr, right); fprintf(stderr, ": %s\n", strerror(errno)); fclose(a); return(2); }
    do {
        na = fread(x, 1, sizeof(x), a); nb = fread(y, 1, sizeof(y), b);
        if(ferror(a) || ferror(b)) { fprintf(stderr, "diffuse: file read error\n"); result = 2; break; }
        if(na != nb || memcmp(x, y, na) != 0) { result = 1; break; }
    } while(na != 0);
    fclose(a); fclose(b); return(result);
}

char *link_target(const char *path)
{
    size_t size = 128;
    char *text;
    ssize_t length;

    while(size <= SIZE_MAX / 2) {
        text = malloc(size + 1);
        if(text == NULL) { return(NULL); }
        length = readlink(path, text, size);
        if(length < 0) { free(text); return(NULL); }
        if((size_t)length < size) { text[length] = '\0'; return(text); }
        free(text); size *= 2;
    }
    errno = ENOMEM; return(NULL);
}

int compare_links(const char *left, const char *right)
{
    char *a = link_target(left), *b;
    int result;

    if(a == NULL) { fprintf(stderr, "diffuse: readlink: %s\n", strerror(errno)); return(2); }
    b = link_target(right);
    if(b == NULL) { fprintf(stderr, "diffuse: readlink: %s\n", strerror(errno)); free(a); return(2); }
    result = strcmp(a, b) != 0;
    free(a); free(b); return(result);
}

int compare_directories(const char *left, const char *right, struct totals *totals)
{
    const char *dirs[] = {left, right};
    DIR *dir;
    struct dirent *entry;
    struct stat info;
    char *a, *b;
    int side, failed, missing;

    for(side = 0; side < 2; side++) {
        dir = opendir(dirs[side]);
        if(dir == NULL) { fprintf(stderr, "diffuse: "); print_safe(stderr, dirs[side]); fprintf(stderr, ": %s\n", strerror(errno)); totals->errors++; continue; }
        for(;;) {
            errno = 0; entry = readdir(dir);
            if(entry == NULL) { if(errno) { fprintf(stderr, "diffuse: directory read error: %s\n", strerror(errno)); totals->errors++; } break; }
            if(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) { continue; }
            a = join(left, entry->d_name); b = join(right, entry->d_name);
            if(a == NULL || b == NULL) { fprintf(stderr, "diffuse: out of memory\n"); free(a); free(b); totals->errors++; break; }
            failed = lstat(side == 0 ? b : a, &info);
            missing = failed && errno == ENOENT;
            if(missing) { totals->different++; if(!totals->quiet) { report(side == 0 ? "only left" : "only right", side == 0 ? a : b, NULL); } }
            else if(failed) { fprintf(stderr, "diffuse: stat: %s\n", strerror(errno)); totals->errors++; }
            else if(side == 0) { compare(a, b, totals); }
            free(a); free(b);
        }
        closedir(dir);
    }
    return(0);
}

char *join(const char *directory, const char *name)
{
    size_t a = strlen(directory), b = strlen(name);
    char *result;

    if(a > SIZE_MAX - b - 2) { return(NULL); }
    result = malloc(a + b + 2);
    if(result != NULL) { memcpy(result, directory, a); result[a] = '/'; memcpy(result + a + 1, name, b + 1); }
    return(result);
}

void report(const char *kind, const char *left, const char *right)
{
    printf("%s: ", kind); print_safe(stdout, left);
    if(right != NULL) { fputs(" <> ", stdout); print_safe(stdout, right); }
    putchar('\n');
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
