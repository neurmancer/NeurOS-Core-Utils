#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <getopt.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

void usage(FILE *out);
int mounts(unsigned int threshold, int zero);
int decode(char *text);
void print_safe(FILE *out, const char *text);

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"threshold", required_argument, NULL, 't'},
        {"zero", no_argument, NULL, '0'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    unsigned int threshold = 90;
    unsigned long value;
    char *end;
    int option, zero = 0, result;

    while((option = getopt_long(argc, argv, "t:0h", options, NULL)) != -1) {
        if(option == 'h') { usage(stdout); return(fflush(stdout) == EOF ? 1 : 0); }
        if(option == '0') { zero = 1; continue; }
        if(option != 't' || optarg[0] == '\0' || !isdigit((unsigned char)optarg[0])) { usage(stderr); return(2); }
        errno = 0; value = strtoul(optarg, &end, 10);
        if(errno || *end || value > 100) { fprintf(stderr, "beacon: threshold must be 0 to 100\n"); return(2); }
        threshold = (unsigned int)value;
    }
    if(optind != argc) { usage(stderr); return(2); }
    result = mounts(threshold, zero);
    if(fflush(stdout) == EOF) { fprintf(stderr, "beacon: output: %s\n", strerror(errno)); return(1); }
    return(result);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: beacon [OPTION]...\nShow mounted filesystems and available space.\n\n");
    fprintf(out, "  -t, --threshold PERCENT  mark usage at or above PERCENT (default: 90)\n");
    fprintf(out, "  -0, --zero               output mount paths separated by NUL\n");
    fprintf(out, "  -h, --help               show this help\n");
}

int mounts(unsigned int threshold, int zero)
{
    FILE *file;
    char *line = NULL, *sep, *field, *save, *mountpoint, *type, *source;
    size_t length = 0;
    struct statvfs info;
    long double size, used, available, percent;
    int i, failed = 0;

    file = fopen("/proc/self/mountinfo", "r");
    if(file == NULL) { fprintf(stderr, "beacon: mountinfo: %s\n", strerror(errno)); return(1); }
    if(!zero) { printf("%-12s %12s %12s %7s  %-8s %s\n", "TYPE", "SIZE MiB", "AVAIL MiB", "USE%", "STATUS", "MOUNT [SOURCE]"); }
    while(getline(&line, &length, file) >= 0) {
        sep = strstr(line, " - ");
        if(sep == NULL) { fprintf(stderr, "beacon: malformed mountinfo\n"); failed = 1; continue; }
        *sep = '\0'; sep += 3;
        save = NULL; field = strtok_r(line, " ", &save); mountpoint = NULL;
        for(i = 1; field != NULL; i++, field = strtok_r(NULL, " ", &save)) { if(i == 5) { mountpoint = field; break; } }
        save = NULL; type = strtok_r(sep, " ", &save); source = strtok_r(NULL, " ", &save);
        if(mountpoint == NULL || type == NULL || source == NULL || decode(mountpoint) != 0 || decode(source) != 0) { fprintf(stderr, "beacon: malformed mountinfo\n"); failed = 1; continue; }
        if(zero) { fwrite(mountpoint, 1, strlen(mountpoint), stdout); putchar('\0'); continue; }
        if(statvfs(mountpoint, &info) != 0) { fprintf(stderr, "beacon: cannot inspect "); print_safe(stderr, mountpoint); fprintf(stderr, ": %s\n", strerror(errno)); failed = 1; continue; }
        size = (long double)info.f_blocks * (long double)info.f_frsize;
        used = ((long double)info.f_blocks - (long double)info.f_bfree) * (long double)info.f_frsize;
        available = (long double)info.f_bavail * (long double)info.f_frsize;
        percent = used + available > 0 ? 100.0L * used / (used + available) : 0;
        printf("%-12.12s %12.1Lf %12.1Lf %6.1Lf%%  %-8s ", type, size / 1048576.0L, available / 1048576.0L, percent, percent >= threshold && size > 0 ? "LOW" : "OK");
        print_safe(stdout, mountpoint); fputs(" [", stdout); print_safe(stdout, source); fputs("]\n", stdout);
    }
    if(ferror(file)) { fprintf(stderr, "beacon: mountinfo: read error\n"); failed = 1; }
    free(line); fclose(file);
    return(failed);
}

int decode(char *text)
{
    char *out = text;
    unsigned int value;

    while(*text) {
        if(*text == '\\') {
            if(!text[1] || !text[2] || !text[3] || text[1] < '0' || text[1] > '7' || text[2] < '0' || text[2] > '7' || text[3] < '0' || text[3] > '7') { return(1); }
            value = (unsigned int)(text[1] - '0') * 64 + (unsigned int)(text[2] - '0') * 8 + (unsigned int)(text[3] - '0');
            if(value == 0 || value > 255) { return(1); }
            *out++ = (char)value; text += 4;
        }
        else { *out++ = *text++; }
    }
    *out = '\0'; return(0);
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
