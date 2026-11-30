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
#include <unistd.h>

char installer[PATH_MAX];
int failures = 0;
int run(char *const args[]);
int matches(const char *path, const char *content);
int write_file(const char *path, const char *content);
int remove_entry(const char *path, const struct stat *info, int type, struct FTW *location);
void check(int condition, const char *name);

int main(void)
{
    static const char *programs[] = {"beacon", "chronicle", "delta", "diffuse", "probe", "pulse", "relic", "scan", "seal", "shade", "signal", "splice", "trace", "vault"};
    char original[PATH_MAX], temp[] = "/tmp/neuros install test-XXXXXX", stage[PATH_MAX], stage2[PATH_MAX], stage3[PATH_MAX], path[PATH_MAX * 2], victim[PATH_MAX];
    char *install[] = {"install.sh", "--destdir", stage, "--prefix", "/usr", NULL};
    char *force[] = {"install.sh", "--force", "--destdir", stage, "--prefix", "/usr", NULL};
    char *manual_conflict[] = {"install.sh", "--destdir", stage2, "--prefix", "/usr", NULL};
    char *default_prefix[] = {"install.sh", "--destdir", stage3, NULL};
    char *bad_prefix[] = {"install.sh", "--prefix", "relative", NULL};
    char *bad_dest[] = {"install.sh", "--destdir=", NULL};
    char *bad_dot[] = {"install.sh", "--prefix", "/usr/../etc", NULL};
    char *help[] = {"install.sh", "--help", NULL};
    struct stat info;
    size_t i;

    if(getcwd(original, sizeof(original)) == NULL || snprintf(installer, sizeof(installer), "%s/install.sh", original) >= (int)sizeof(installer) || mkdtemp(temp) == NULL || snprintf(stage, sizeof(stage), "%s/stage one", temp) >= (int)sizeof(stage) || snprintf(stage2, sizeof(stage2), "%s/stage two", temp) >= (int)sizeof(stage2) || snprintf(stage3, sizeof(stage3), "%s/stage three", temp) >= (int)sizeof(stage3) || chdir("/") != 0) { fprintf(stderr, "install check: setup: %s\n", strerror(errno)); return(1); }
    check(mkdir(stage, 0700) == 0 && snprintf(path, sizeof(path), "%s/usr", stage) < (int)sizeof(path) && mkdir(path, 0700) == 0, "staging fixture");
    check(run(help) == 0 && run(bad_prefix) == 2 && run(bad_dest) == 2 && run(bad_dot) == 2, "help and invalid paths");
    check(run(install) == 0, "staged installation from another directory");
    for(i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        snprintf(path, sizeof(path), "%s/usr/bin/%s", stage, programs[i]);
        check(stat(path, &info) == 0 && S_ISREG(info.st_mode) && (info.st_mode & 0777) == 0755, "installed executable and mode");
        snprintf(path, sizeof(path), "%s/usr/share/man/man1/%s.1", stage, programs[i]);
        check(stat(path, &info) == 0 && S_ISREG(info.st_mode) && (info.st_mode & 0777) == 0644, "installed manual and mode");
    }
    snprintf(path, sizeof(path), "%s/usr", stage);
    check(stat(path, &info) == 0 && (info.st_mode & 0777) == 0700, "existing directory permissions preserved");
    snprintf(path, sizeof(path), "%s/usr/bin/scan", stage);
    check(unlink(path) == 0 && write_file(path, "keep me") == 0 && run(install) == 1 && matches(path, "keep me"), "existing file blocks installation");
    snprintf(victim, sizeof(victim), "%s/victim", temp);
    check(write_file(victim, "victim") == 0 && unlink(path) == 0 && symlink(victim, path) == 0 && run(install) == 1 && matches(victim, "victim"), "symlink conflict blocks installation");
    check(run(force) == 0 && lstat(path, &info) == 0 && S_ISREG(info.st_mode) && matches(victim, "victim"), "force replaces link without touching target");
    check(mkdir(stage3, 0700) == 0 && run(default_prefix) == 0, "default prefix staged installation");
    snprintf(path, sizeof(path), "%s/usr/local/bin/relic", stage3); check(access(path, X_OK) == 0, "default binary location");
    snprintf(path, sizeof(path), "%s/usr/local/share/man/man1/relic.1", stage3); check(access(path, R_OK) == 0, "default manual location");
    check(mkdir(stage2, 0700) == 0, "manual conflict fixture root");
    snprintf(path, sizeof(path), "%s/usr", stage2); check(mkdir(path, 0700) == 0, "manual fixture usr");
    snprintf(path, sizeof(path), "%s/usr/share", stage2); check(mkdir(path, 0700) == 0, "manual fixture share");
    snprintf(path, sizeof(path), "%s/usr/share/man", stage2); check(mkdir(path, 0700) == 0, "manual fixture man");
    snprintf(path, sizeof(path), "%s/usr/share/man/man1", stage2); check(mkdir(path, 0700) == 0, "manual fixture man1");
    snprintf(path, sizeof(path), "%s/usr/share/man/man1/scan.1", stage2); check(write_file(path, "existing manual") == 0 && run(manual_conflict) == 1 && matches(path, "existing manual"), "manual conflict blocks installation");
    snprintf(path, sizeof(path), "%s/usr/bin/scan", stage2); check(access(path, F_OK) != 0, "manual conflict installs no binaries");
    if(chdir(original) != 0 || nftw(temp, remove_entry, 32, FTW_DEPTH | FTW_PHYS) != 0) { fprintf(stderr, "install check: cleanup failed\n"); failures++; }
    if(failures) { fprintf(stderr, "%d installer check(s) failed\n", failures); return(1); }
    puts("Installer checks passed."); return(0);
}

int run(char *const args[])
{
    pid_t child = fork();
    int fd, status;

    if(child < 0) { return(-1); }
    if(child == 0) {
        fd = open("/dev/null", O_WRONLY);
        if(fd < 0 || dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) { _exit(127); }
        close(fd); execv(installer, args); _exit(127);
    }
    while(waitpid(child, &status, 0) < 0) { if(errno != EINTR) { return(-1); } }
    return(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

int matches(const char *path, const char *content)
{
    FILE *file = fopen(path, "rb");
    char buffer[256];
    size_t count;
    int result;

    if(file == NULL) { return(0); }
    count = fread(buffer, 1, sizeof(buffer), file);
    result = !ferror(file) && count == strlen(content) && memcmp(buffer, content, count) == 0;
    fclose(file); return(result);
}

int write_file(const char *path, const char *content)
{
    FILE *file = fopen(path, "wb");
    int result;

    if(file == NULL) { return(1); }
    result = fwrite(content, 1, strlen(content), file) != strlen(content);
    if(fclose(file) != 0) { result = 1; }
    return(result);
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
