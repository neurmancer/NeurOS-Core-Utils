#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <getopt.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/utsname.h>
#include <unistd.h>

void usage(FILE *out);
int report(void);
int memory(void);
int network(void);
void safe_text(const char *text);

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    int option, result;

    while((option = getopt_long(argc, argv, "h", options, NULL)) != -1) {
        if(option == 'h') { usage(stdout); return(fflush(stdout) == EOF ? 1 : 0); }
        usage(stderr); return(2);
    }
    if(optind != argc) { usage(stderr); return(2); }
    result = report();
    if(fflush(stdout) == EOF) { fprintf(stderr, "probe: output: %s\n", strerror(errno)); return(1); }
    return(result);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: probe [--help]\nPrint a sanitized Linux troubleshooting report.\n");
}

int report(void)
{
    struct utsname system;
    long cpus;
    int failed = 0;

    if(uname(&system) != 0) { fprintf(stderr, "probe: uname: %s\n", strerror(errno)); failed = 1; }
    else {
        fputs("System: ", stdout); safe_text(system.sysname); putchar('\n');
        fputs("Kernel: ", stdout); safe_text(system.release); putchar('\n');
        fputs("Architecture: ", stdout); safe_text(system.machine); putchar('\n');
    }
    cpus = sysconf(_SC_NPROCESSORS_ONLN);
    if(cpus < 1) { fprintf(stderr, "probe: cannot read online CPU count\n"); failed = 1; }
    else { printf("Online CPUs: %ld\n", cpus); }
    if(memory() != 0) { failed = 1; }
    if(network() != 0) { failed = 1; }
    return(failed);
}

int memory(void)
{
    FILE *file;
    char line[256];
    unsigned long long total = 0, available = 0, swap = 0;
    int found_total = 0, found_available = 0, found_swap = 0;

    file = fopen("/proc/meminfo", "r");
    if(file == NULL) { fprintf(stderr, "probe: /proc/meminfo: %s\n", strerror(errno)); return(1); }
    while(fgets(line, sizeof(line), file) != NULL) {
        if(sscanf(line, "MemTotal: %llu kB", &total) == 1) { found_total = 1; }
        if(sscanf(line, "MemAvailable: %llu kB", &available) == 1) { found_available = 1; }
        if(sscanf(line, "SwapTotal: %llu kB", &swap) == 1) { found_swap = 1; }
    }
    if(ferror(file)) { found_total = 0; }
    fclose(file);
    if(!found_total || !found_available || !found_swap) { fprintf(stderr, "probe: incomplete memory information\n"); return(1); }
    printf("Memory total: %llu KiB\nMemory available: %llu KiB\nSwap total: %llu KiB\n", total, available, swap);
    return(0);
}

int network(void)
{
    struct ifaddrs *interfaces, *item;
    unsigned long ipv4 = 0, ipv6 = 0;

    if(getifaddrs(&interfaces) != 0) { fprintf(stderr, "probe: network: %s\n", strerror(errno)); return(1); }
    for(item = interfaces; item != NULL; item = item->ifa_next) {
        if(item->ifa_addr == NULL) { continue; }
        if(item->ifa_addr->sa_family == AF_INET) { ipv4++; }
        else if(item->ifa_addr->sa_family == AF_INET6) { ipv6++; }
    }
    freeifaddrs(interfaces);
    printf("Network addresses: %lu IPv4, %lu IPv6 (including loopback)\n", ipv4, ipv6);
    return(0);
}

void safe_text(const char *text)
{
    const unsigned char *p = (const unsigned char *)text;

    while(*p) {
        if(*p < 32 || *p >= 127 || *p == '\\') { printf("\\x%02X", *p); }
        else { putchar(*p); }
        p++;
    }
}
