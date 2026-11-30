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

char binary[PATH_MAX];
int failures = 0;
int run(char *const args[], const char *output);
int make_file(const char *path, off_t size);
int equals(const char *path, const char *text, size_t length);
int contains(const char *path, const char *text);
int ordered(const char *path, const char *first, const char *second);
int remove_entry(const char *path, const struct stat *info, int type, struct FTW *location);
void check(int condition, const char *name);

int main(void)
{
    char original[PATH_MAX], temp[] = "/tmp/neuros-scan-XXXXXX";
    struct timespec a_time[2] = {{300, 2}, {300, 2}};
    struct timespec b_time[2] = {{300, 1}, {300, 1}};
    struct timespec c_time[2] = {{200, 0}, {200, 0}};
    char *name[] = {"scan", "data", NULL};
    char *size[] = {"scan", "--sort=size", "data", NULL};
    char *short_size[] = {"scan", "-S", "data", NULL};
    char *time[] = {"scan", "--sort", "time", "data", NULL};
    char *reverse[] = {"scan", "-r", "--sort=time", "data", NULL};
    char *zero[] = {"scan", "-0S", "data", NULL};
    char *link_sort[] = {"scan", "-0S", "data", NULL};
    char *human[] = {"scan", "-lH", "data/large", NULL};
    char *human_byte[] = {"scan", "-lH", "data/a", NULL};
    char *disk_human[] = {"scan", "--human-readable", "--disk-usage", "data", NULL};
    char *bad_sort[] = {"scan", "--sort=other", "data", NULL};
    char *missing_sort[] = {"scan", "--sort", NULL};
    char *bad_zero[] = {"scan", "-0l", "data", NULL};
    char *tree[] = {"scan", "-tS", "data/sub", NULL};
    char *help[] = {"scan", "--help", NULL};
    static const char expected_zero[] = "data/large\0data/a\0data/b\0";
    static const char expected_links[] = "data/large\0data/00link\0data/odd\nname\0data/a\0data/b\0";

    if(getcwd(original, sizeof(original)) == NULL || snprintf(binary, sizeof(binary), "%s/build/scan", original) >= (int)sizeof(binary) || mkdtemp(temp) == NULL || chdir(temp) != 0) { fprintf(stderr, "scan check: setup: %s\n", strerror(errno)); return(1); }
    check(mkdir("data", 0700) == 0 && make_file("data/a", 2) == 0 && make_file("data/b", 2) == 0 && make_file("data/large", 2048) == 0, "create fixtures");
    check(utimensat(AT_FDCWD, "data/a", a_time, 0) == 0 && utimensat(AT_FDCWD, "data/b", b_time, 0) == 0 && utimensat(AT_FDCWD, "data/large", c_time, 0) == 0, "set nanosecond timestamps");
    check(run(name, "output") == 0 && equals("output", "a\nb\nlarge\n", 10), "default name sort");
    check(run(size, "output") == 0 && equals("output", "large\na\nb\n", 10), "size sort and name ties");
    check(run(short_size, "output") == 0 && equals("output", "large\na\nb\n", 10), "short size sort");
    check(run(time, "output") == 0 && equals("output", "a\nb\nlarge\n", 10), "time sort and nanoseconds");
    check(run(reverse, "output") == 0 && equals("output", "large\nb\na\n", 10), "reverse time sort");
    check(run(zero, "output") == 0 && equals("output", expected_zero, sizeof(expected_zero) - 1), "sorted NUL paths");
    check(run(human, "output") == 0 && contains("output", "2.0 KiB"), "human-readable KiB");
    check(run(human_byte, "output") == 0 && contains("output", "2 B"), "human-readable bytes");
    check(run(disk_human, "output") == 0 && contains("output", " B "), "human-readable disk usage");
    check(run(bad_sort, "output") == 2 && run(missing_sort, "output") == 2 && run(bad_zero, "output") == 2, "invalid options");
    check(run(help, "/dev/full") == 1, "help output failure");
    check(symlink("large", "data/00link") == 0 && make_file("data/odd\nname", 4) == 0 && make_file("data/.hidden", 10000) == 0, "unusual path fixtures");
    check(run(link_sort, "output") == 0 && equals("output", expected_links, sizeof(expected_links) - 1), "sort links by their own size and preserve unusual paths");
    check(mkdir("data/sub", 0700) == 0 && make_file("data/sub/x", 1) == 0 && make_file("data/sub/y", 8) == 0, "tree fixtures");
    check(run(tree, "output") == 0 && ordered("output", "|-- y", "`-- x"), "tree size sort");
    if(chdir(original) != 0 || nftw(temp, remove_entry, 32, FTW_DEPTH | FTW_PHYS) != 0) { fprintf(stderr, "scan check: cleanup failed\n"); failures++; }
    if(failures) { fprintf(stderr, "%d scan check(s) failed\n", failures); return(1); }
    puts("Scan checks passed."); return(0);
}

int run(char *const args[], const char *output)
{
    pid_t pid = fork();
    int out, error, status;

    if(pid < 0) { return(-1); }
    if(pid == 0) {
        out = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        error = open("/dev/null", O_WRONLY);
        if(out < 0 || error < 0 || dup2(out, STDOUT_FILENO) < 0 || dup2(error, STDERR_FILENO) < 0) { _exit(127); }
        close(out); close(error); execv(binary, args); _exit(127);
    }
    while(waitpid(pid, &status, 0) < 0) { if(errno != EINTR) { return(-1); } }
    return(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

int make_file(const char *path, off_t size)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600), result;

    if(fd < 0) { return(1); }
    result = ftruncate(fd, size);
    if(close(fd) != 0) { result = 1; }
    return(result);
}

int equals(const char *path, const char *text, size_t length)
{
    FILE *file = fopen(path, "rb");
    char buffer[512];
    size_t count;
    int result;

    if(file == NULL) { return(0); }
    count = fread(buffer, 1, sizeof(buffer), file);
    result = !ferror(file) && count == length && memcmp(buffer, text, length) == 0;
    fclose(file); return(result);
}

int contains(const char *path, const char *text)
{
    FILE *file = fopen(path, "rb");
    char buffer[2048];
    size_t count;

    if(file == NULL) { return(0); }
    count = fread(buffer, 1, sizeof(buffer) - 1, file); buffer[count] = '\0';
    fclose(file); return(strstr(buffer, text) != NULL);
}

int ordered(const char *path, const char *first, const char *second)
{
    FILE *file = fopen(path, "rb");
    char buffer[2048], *a, *b;
    size_t count;

    if(file == NULL) { return(0); }
    count = fread(buffer, 1, sizeof(buffer) - 1, file); buffer[count] = '\0';
    fclose(file); a = strstr(buffer, first); b = strstr(buffer, second);
    return(a != NULL && b != NULL && a < b);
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
