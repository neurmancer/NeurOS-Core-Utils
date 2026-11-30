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
int run(char *const args[]);
int run_log(char *const args[], const char *log);
int file_contains(const char *path, const char *text);
int write_file(const char *path, const char *contents);
int same_file(const char *path, const char *contents);
int make_large(const char *path);
int same_large(const char *path);
int same_link(const char *path, const char *target);
int remove_entry(const char *path, const struct stat *info, int type, struct FTW *location);
void check(int condition, const char *label);

int main(void)
{
    char original[PATH_MAX], temp[] = "/tmp/neuros-delta-XXXXXX";
    struct stat source, dest;
    struct timespec times[2] = {{1700000000, 123456789}, {1700000001, 987654321}};
    char *missing_r[] = {"delta", "copy", "tree", "no-r", NULL};
    char *dry[] = {"delta", "-rn", "copy", "tree", "preview", NULL};
    char *copy[] = {"delta", "-rv", "copy", "tree", "backup", NULL};
    char *inside[] = {"delta", "-r", "copy", "tree", "tree/nested", NULL};
    char *alias[] = {"delta", "-r", "copy", "tree", "alias/nested", NULL};
    char *linkcopy[] = {"delta", "copy", "tree/link", "link-copy", NULL};
    char *special[] = {"delta", "-r", "copy", "special", "partial", NULL};
    char *merge_dry[] = {"delta", "-rn", "--merge", "--skip-existing", "copy", "merge-src", "merge-dst", NULL};
    char *merge_fail[] = {"delta", "-r", "--merge", "copy", "merge-src", "merge-dst", NULL};
    char *merge_skip[] = {"delta", "-rv", "--merge", "--skip-existing", "--progress", "copy", "merge-src", "merge-dst", NULL};
    char *same_merge[] = {"delta", "-r", "--merge", "copy", "tree", "tree", NULL};
    char *ancestor_merge[] = {"delta", "-r", "--merge", "copy", "ancestor/source", "ancestor", NULL};
    char *recurse_move[] = {"delta", "-r", "move", "tree", "moved", NULL};

    if(getcwd(original, sizeof(original)) == NULL || snprintf(binary, sizeof(binary), "%s/build/delta", original) >= (int)sizeof(binary) || mkdtemp(temp) == NULL || chdir(temp) != 0) { fprintf(stderr, "delta check: setup: %s\n", strerror(errno)); return(1); }
    check(mkdir("tree", 0700) == 0 && mkdir("tree/dir", 0700) == 0 && mkdir("tree/empty", 0700) == 0, "create directories");
    check(write_file("tree/dir/file\nname", "data\n") == 0 && write_file("tree/.hidden", "hidden") == 0, "create files");
    check(make_large("tree/dir/large") == 0, "create large file");
    check(symlink("dir/file\nname", "tree/link") == 0 && symlink("missing", "tree/dangling") == 0 && symlink("tree", "alias") == 0, "create symlinks");
    check(chmod("tree/dir", 0751) == 0 && utimensat(AT_FDCWD, "tree/dir", times, 0) == 0, "set directory metadata");
    check(run(missing_r) == 1 && access("no-r", F_OK) != 0, "directory requires recursive");
    check(run(inside) == 1 && access("tree/nested", F_OK) != 0, "reject destination inside source");
    check(run(alias) == 1 && access("tree/nested", F_OK) != 0, "reject symlinked destination inside source");
    check(run(dry) == 0 && access("preview", F_OK) != 0, "dry run leaves no destination");
    check(run(copy) == 0, "recursive verified copy");
    check(same_file("backup/dir/file\nname", "data\n") && same_file("backup/.hidden", "hidden"), "nested and hidden file contents");
    check(same_large("backup/dir/large"), "large file across buffer boundaries");
    check(stat("backup/empty", &dest) == 0 && S_ISDIR(dest.st_mode), "empty directory");
    check(same_link("backup/link", "dir/file\nname") && same_link("backup/dangling", "missing"), "preserve symlinks");
    check(stat("tree/dir", &source) == 0 && stat("backup/dir", &dest) == 0 && (source.st_mode & 0777) == (dest.st_mode & 0777) && source.st_mtim.tv_sec == dest.st_mtim.tv_sec && source.st_mtim.tv_nsec == dest.st_mtim.tv_nsec, "directory mode and time");
    check(run(copy) == 1 && same_file("backup/.hidden", "hidden"), "existing destination is preserved");
    check(run(linkcopy) == 0 && same_link("link-copy", "dir/file\nname"), "copy top-level symlink");
    check(mkdir("special", 0700) == 0 && mkfifo("special/fifo", 0600) == 0 && write_file("special/file", "ok") == 0, "special fixture");
    check(run(special) == 1 && same_file("partial/file", "ok") && lstat("partial/fifo", &dest) != 0, "special entry fails without blocking and copies siblings");
    check(mkdir("merge-src", 0700) == 0 && mkdir("merge-src/link", 0700) == 0 && mkdir("merge-dst", 0700) == 0 && mkdir("outside", 0700) == 0, "merge fixture directories");
    check(write_file("merge-src/conflict", "new") == 0 && write_file("merge-src/new", "added") == 0 && write_file("merge-src/link/escape", "danger") == 0 && write_file("merge-dst/conflict", "old") == 0 && symlink("../outside", "merge-dst/link") == 0, "merge fixture files");
    check(chmod("merge-dst", 0751) == 0, "existing directory mode");
    check(run(merge_dry) == 0 && access("merge-dst/new", F_OK) != 0 && same_file("merge-dst/conflict", "old"), "merge dry run");
    check(run(merge_fail) == 1 && same_file("merge-dst/conflict", "old") && access("outside/escape", F_OK) != 0, "merge conflict never overwrites or follows symlinks");
    check(unlink("merge-dst/new") == 0, "reset merge fixture");
    check(run_log(merge_skip, "progress.log") == 0 && same_file("merge-dst/new", "added") && same_file("merge-dst/conflict", "old") && access("outside/escape", F_OK) != 0, "merge skip conflicts");
    check(stat("merge-dst", &dest) == 0 && (dest.st_mode & 0777) == 0751, "merge preserves existing directory mode");
    check(file_contains("progress.log", "finished | files 1/~") && file_contains("progress.log", "skipped 2"), "overall progress and skipped count");
    check(run(same_merge) == 1, "reject same directory merge");
    check(mkdir("ancestor", 0700) == 0 && mkdir("ancestor/source", 0700) == 0 && mkdir("ancestor/source/source", 0700) == 0, "ancestor merge fixture");
    check(run(ancestor_merge) == 1, "reject merging into source ancestor during traversal");
    check(run(recurse_move) == 2, "recursive move option rejected");
    if(chdir(original) != 0 || nftw(temp, remove_entry, 32, FTW_DEPTH | FTW_PHYS) != 0) { fprintf(stderr, "delta check: cleanup failed\n"); failures++; }
    if(failures) { fprintf(stderr, "%d delta check(s) failed\n", failures); return(1); }
    puts("Delta recursive checks passed."); return(0);
}

int run(char *const args[])
{
    return(run_log(args, NULL));
}

int run_log(char *const args[], const char *log)
{
    pid_t pid = fork();
    int fd, errfd, status;

    if(pid < 0) { return(-1); }
    if(pid == 0) {
        fd = open("/dev/null", O_WRONLY);
        errfd = log != NULL ? open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600) : dup(fd);
        if(fd < 0 || errfd < 0 || dup2(fd, STDOUT_FILENO) < 0 || dup2(errfd, STDERR_FILENO) < 0) { _exit(127); }
        close(fd); close(errfd); execv(binary, args); _exit(127);
    }
    while(waitpid(pid, &status, 0) < 0) { if(errno != EINTR) { return(-1); } }
    return(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

int write_file(const char *path, const char *contents)
{
    FILE *file = fopen(path, "wb");
    int failed;

    if(file == NULL) { return(1); }
    failed = fwrite(contents, 1, strlen(contents), file) != strlen(contents);
    if(fclose(file) != 0) { failed = 1; }
    return(failed);
}

int same_file(const char *path, const char *contents)
{
    char buffer[256];
    FILE *file = fopen(path, "rb");
    size_t size;
    int match;

    if(file == NULL) { return(0); }
    size = fread(buffer, 1, sizeof(buffer), file);
    match = !ferror(file) && size == strlen(contents) && memcmp(buffer, contents, size) == 0;
    fclose(file); return(match);
}

int file_contains(const char *path, const char *text)
{
    char buffer[8192];
    FILE *file = fopen(path, "rb");
    size_t size;

    if(file == NULL) { return(0); }
    size = fread(buffer, 1, sizeof(buffer) - 1, file);
    buffer[size] = '\0';
    fclose(file);
    return(strstr(buffer, text) != NULL);
}

int make_large(const char *path)
{
    FILE *file = fopen(path, "wb");
    unsigned int i;
    int failed = 0;

    if(file == NULL) { return(1); }
    for(i = 0; i < 200003; i++) { if(fputc((int)(i % 251), file) == EOF) { failed = 1; break; } }
    if(fclose(file) != 0) { failed = 1; }
    return(failed);
}

int same_large(const char *path)
{
    FILE *file = fopen(path, "rb");
    unsigned int i;
    int byte, match = 1;

    if(file == NULL) { return(0); }
    for(i = 0; i < 200003; i++) { byte = fgetc(file); if(byte != (int)(i % 251)) { match = 0; break; } }
    if(match && fgetc(file) != EOF) { match = 0; }
    if(ferror(file)) { match = 0; }
    fclose(file); return(match);
}

int same_link(const char *path, const char *target)
{
    char buffer[256];
    ssize_t length = readlink(path, buffer, sizeof(buffer));

    return(length >= 0 && (size_t)length == strlen(target) && memcmp(buffer, target, (size_t)length) == 0);
}

int remove_entry(const char *path, const struct stat *info, int type, struct FTW *location)
{
    (void)info; (void)type; (void)location;
    return(remove(path));
}

void check(int condition, const char *label)
{
    if(!condition) { fprintf(stderr, "FAIL: %s\n", label); failures++; }
}
