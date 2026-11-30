#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct timestamp_case {
    time_t seconds;
    long nanoseconds;
    const char *expected;
};

char binary_dir[PATH_MAX];
char failure_library[PATH_MAX];
int failures = 0;
int run(char *const args[], const char *output, const char *error, const char *failure);
int equals(const char *path, const char *text);
int contains(const char *path, const char *text);
int remove_entry(const char *path, const struct stat *info, int type, struct FTW *location);
void check(int condition, const char *name);

int main(void)
{
    static const struct timestamp_case timestamps[] = {
        {-2, 1, "-1.999999999 stamp\n"},
        {-2, 500000000, "-1.500000000 stamp\n"},
        {-1, 0, "-1.000000000 stamp\n"},
        {-1, 500000000, "-0.500000000 stamp\n"},
        {-1, 999999999, "-0.000000001 stamp\n"},
        {0, 0, "0.000000000 stamp\n"},
        {0, 1, "0.000000001 stamp\n"},
        {1, 500000000, "1.500000000 stamp\n"}
    };
    char original[PATH_MAX], temp[] = "/tmp/neuros-regressions-XXXXXX";
    char *chronicle[] = {"chronicle", "stamp", NULL};
    char *since_negative[] = {"chronicle", "--since", "-1", "stamp", NULL};
    char *since_zero[] = {"chronicle", "--since", "0", "stamp", NULL};
    char *trace[] = {"trace", "--help", NULL};
    char *relic[] = {"relic", "--help", NULL};
    char *signal[] = {"signal", "--help", NULL};
    char *splice[] = {"splice", "-f", "1", NULL};
    char *bad_splice[] = {"splice", "-f", "0", NULL};
    struct timespec values[2];
    struct stat info;
    size_t i;
    int fd;
    char failure[16];

    if(getcwd(original, sizeof(original)) == NULL || snprintf(binary_dir, sizeof(binary_dir), "%s/build", original) >= (int)sizeof(binary_dir) || snprintf(failure_library, sizeof(failure_library), "%s/build/fail-realloc.so", original) >= (int)sizeof(failure_library) || mkdtemp(temp) == NULL || chdir(temp) != 0) { fprintf(stderr, "regressions: setup: %s\n", strerror(errno)); return(1); }
    fd = open("stamp", O_WRONLY | O_CREAT | O_EXCL, 0600);
    check(fd >= 0, "create timestamp fixture");
    if(fd >= 0) { close(fd); }
    for(i = 0; i < sizeof(timestamps) / sizeof(timestamps[0]); i++) {
        values[0].tv_sec = timestamps[i].seconds; values[0].tv_nsec = timestamps[i].nanoseconds;
        values[1] = values[0];
        check(utimensat(AT_FDCWD, "stamp", values, 0) == 0 && stat("stamp", &info) == 0 && info.st_mtim.tv_sec == values[1].tv_sec && info.st_mtim.tv_nsec == values[1].tv_nsec, "set exact timestamp");
        check(run(chronicle, "output", "error", NULL) == 0 && equals("output", timestamps[i].expected), timestamps[i].expected);
    }
    values[0].tv_sec = -1; values[0].tv_nsec = 500000000; values[1] = values[0];
    check(utimensat(AT_FDCWD, "stamp", values, 0) == 0 && run(since_negative, "output", "error", NULL) == 0 && equals("output", "-0.500000000 stamp\n"), "negative timestamp included by since");
    check(run(since_zero, "output", "error", NULL) == 0 && equals("output", ""), "negative timestamp excluded by since");
    check(run(trace, "/dev/full", "error", NULL) == 1 && contains("error", "trace: output:"), "trace help output error");
    check(run(relic, "/dev/full", "error", NULL) == 1 && contains("error", "relic: output:"), "relic help output error");
    check(run(signal, "/dev/full", "error", NULL) == 2 && contains("error", "signal: output:"), "signal help output error");
    check(run(trace, "output", "error", NULL) == 0 && run(relic, "output", "error", NULL) == 0 && run(signal, "output", "error", NULL) == 0, "help succeeds normally");
    for(i = 1; i <= 4; i++) {
        snprintf(failure, sizeof(failure), "%zu", i);
        check(run(splice, "output", "error", failure) == 1 && contains("error", "out of memory"), "splice allocation failure status");
    }
    check(run(bad_splice, "output", "error", NULL) == 2, "splice invalid field status");
    if(chdir(original) != 0 || nftw(temp, remove_entry, 32, FTW_DEPTH | FTW_PHYS) != 0) { fprintf(stderr, "regressions: cleanup failed\n"); failures++; }
    if(failures) { fprintf(stderr, "%d regression check(s) failed\n", failures); return(1); }
    puts("Documentation regression checks passed."); return(0);
}

int run(char *const args[], const char *output, const char *error, const char *failure)
{
    char path[PATH_MAX];
    pid_t pid;
    int out, err, status;

    if(snprintf(path, sizeof(path), "%s/%s", binary_dir, args[0]) >= (int)sizeof(path)) { return(-1); }
    pid = fork();
    if(pid < 0) { return(-1); }
    if(pid == 0) {
        out = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        err = open(error, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if(out < 0 || err < 0 || dup2(out, STDOUT_FILENO) < 0 || dup2(err, STDERR_FILENO) < 0) { _exit(127); }
        close(out); close(err);
        if(failure != NULL && (setenv("LD_PRELOAD", failure_library, 1) != 0 || setenv("NEUROS_TEST_FAIL_REALLOC", failure, 1) != 0)) { _exit(127); }
        execv(path, args); _exit(127);
    }
    while(waitpid(pid, &status, 0) < 0) { if(errno != EINTR) { return(-1); } }
    return(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

int equals(const char *path, const char *text)
{
    FILE *file = fopen(path, "rb");
    char buffer[512];
    size_t count;
    int result;

    if(file == NULL) { return(0); }
    count = fread(buffer, 1, sizeof(buffer), file);
    result = !ferror(file) && count == strlen(text) && memcmp(buffer, text, count) == 0;
    fclose(file); return(result);
}

int contains(const char *path, const char *text)
{
    FILE *file = fopen(path, "rb");
    char buffer[512];
    size_t count;

    if(file == NULL) { return(0); }
    count = fread(buffer, 1, sizeof(buffer) - 1, file); buffer[count] = '\0';
    fclose(file); return(strstr(buffer, text) != NULL);
}

int remove_entry(const char *path, const struct stat *info, int type, struct FTW *location)
{
    (void)info; (void)type; (void)location;
    return(remove(path));
}

void check(int condition, const char *name)
{
    if(!condition) { fprintf(stderr, "FAIL: %s\n", name); failures++; }
}
