#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#include <archive.h>
#include <archive_entry.h>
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
int run_output(char *const args[], const char *path);
int file_contains(const char *path, const char *needle);
int write_file(const char *path, const char *content);
int matches(const char *path, const char *content);
int same_link(const char *path, const char *target);
int archive_entry_add(struct archive *archive, const char *name, int type, const char *target, const char *data, size_t size);
int make_special_archive(const char *path, int mode);
int tamper(const char *path, const char *needle);
int make_bad_archive(const char *path, const char *name, int link);
int remove_entry(const char *path, const struct stat *info, int type, struct FTW *location);
void check(int condition, const char *name);

int main(void)
{
    char original[PATH_MAX], temp[] = "/tmp/neuros-vault-XXXXXX";
    struct stat info, original_info;
    struct timespec times[2] = {{1700000000, 123456789}, {1700000001, 987654321}};
    char *create[] = {"vault", "create", "archive.tar", "tree", NULL};
    char *verify[] = {"vault", "verify", "archive.tar", NULL};
    char *list[] = {"vault", "list", "archive.tar", NULL};
    char *extract[] = {"vault", "extract", "archive.tar", "restored", NULL};
    char *corrupt_extract[] = {"vault", "extract", "archive.tar", "bad-output", NULL};
    char *unsafe_extract[] = {"vault", "extract", "unsafe.tar", "unsafe-output", NULL};
    char *link_archive[] = {"vault", "create", "link.tar", "tree/link", NULL};
    char *verify_link[] = {"vault", "verify", "link.tar", NULL};
    char *extract_link[] = {"vault", "extract", "link.tar", "link-output", NULL};
    char *legacy_verify[] = {"vault", "verify", "legacy.tar", NULL};
    char *legacy_extract[] = {"vault", "extract", "legacy.tar", "legacy-output", NULL};
    char *conflict_extract[] = {"vault", "extract", "conflict.tar", "conflict-output", NULL};
    char *legacy_name_verify[] = {"vault", "verify", "legacy-name.tar", NULL};
    char *legacy_name_extract[] = {"vault", "extract", "legacy-name.tar", "legacy-name-output", NULL};
    char *legacy_link_verify[] = {"vault", "verify", "legacy-link.tar", NULL};
    char *legacy_link_extract[] = {"vault", "extract", "legacy-link.tar", "legacy-link-output", NULL};
    char *mismatch_verify[] = {"vault", "verify", "mismatch.tar", NULL};
    char *mismatch_extract[] = {"vault", "extract", "mismatch.tar", "mismatch-output", NULL};
    char *overlap[] = {"vault", "create", "overlap.tar", "tree", "tree/data", NULL};
    char *self[] = {"vault", "create", "tree/inside.tar", "tree", NULL};

    if(getcwd(original, sizeof(original)) == NULL || snprintf(binary, sizeof(binary), "%s/build/vault", original) >= (int)sizeof(binary) || mkdtemp(temp) == NULL || chdir(temp) != 0) { fprintf(stderr, "vault check: setup: %s\n", strerror(errno)); return(1); }
    check(mkdir("tree", 0700) == 0 && mkdir("tree/empty", 0700) == 0 && mkdir("tree/dir", 0700) == 0, "directory fixture");
    check(write_file("tree/data", "a distinct payload\n") == 0 && write_file("tree/dir/odd\nname", "hello") == 0 && write_file("tree/.hidden", "") == 0, "file fixtures");
    check(write_file("tree/dir/bad\377name", "bytes") == 0, "non-UTF-8 filename fixture");
    check(symlink("data", "tree/link") == 0 && symlink("../missing", "tree/dangling") == 0 && symlink("/tmp/outside", "tree/absolute") == 0 && symlink(".", "tree/loop") == 0 && symlink("bad\377target", "tree/bytes-link") == 0, "symlink fixtures");
    check(utimensat(AT_FDCWD, "tree/link", times, AT_SYMLINK_NOFOLLOW) == 0, "symlink timestamp fixture");
    check(chmod("tree/dir", 0751) == 0 && utimensat(AT_FDCWD, "tree/dir", times, 0) == 0 && utimensat(AT_FDCWD, "tree/data", times, 0) == 0, "directory metadata fixture");
    check(run(create) == 0 && run(verify) == 0 && run(list) == 0, "recursive create, verify and list");
    check(run_output(list, "listing") == 0 && file_contains("listing", "tree/link -> data\n") && file_contains("listing", "tree/bytes-link -> bad\\xFFtarget\n"), "listing displays escaped link targets");
    check(run(extract) == 0 && matches("restored/tree/data", "a distinct payload\n") && matches("restored/tree/dir/odd\nname", "hello") && matches("restored/tree/.hidden", ""), "recursive extraction");
    check(same_link("restored/tree/link", "data") && same_link("restored/tree/dangling", "../missing") && same_link("restored/tree/absolute", "/tmp/outside") && same_link("restored/tree/loop", ".") && same_link("restored/tree/bytes-link", "bad\377target"), "symlink targets preserved");
    check(lstat("tree/link", &original_info) == 0 && lstat("restored/tree/link", &info) == 0 && info.st_mtim.tv_sec == original_info.st_mtim.tv_sec && info.st_mtim.tv_nsec == original_info.st_mtim.tv_nsec, "symlink timestamp preserved");
    check(matches("restored/tree/dir/bad\377name", "bytes"), "non-UTF-8 filename round trip");
    check(stat("restored/tree/empty", &info) == 0 && S_ISDIR(info.st_mode), "empty directory restored");
    check(stat("tree/dir", &original_info) == 0 && stat("restored/tree/dir", &info) == 0 && (info.st_mode & 0777) == (original_info.st_mode & 0777) && info.st_mtim.tv_sec == original_info.st_mtim.tv_sec && info.st_mtim.tv_nsec == original_info.st_mtim.tv_nsec, "directory mode and timestamp");
    check(stat("tree/data", &original_info) == 0 && stat("restored/tree/data", &info) == 0 && info.st_mtim.tv_sec == original_info.st_mtim.tv_sec && info.st_mtim.tv_nsec == original_info.st_mtim.tv_nsec, "file timestamp precision");
    check(run(extract) == 2 && matches("restored/tree/data", "a distinct payload\n"), "existing destination rejected");
    check(run(create) == 2, "existing archive rejected");
    check(run(overlap) == 2, "duplicate paths rejected");
    check(run(link_archive) == 0 && run(verify_link) == 0 && run(extract_link) == 0 && same_link("link-output/tree/link", "data"), "top-level symlink round trip");
    check(run(self) == 2, "archive inside source rejected");
    check(make_special_archive("legacy.tar", 0) == 0 && run(legacy_verify) == 0 && run(legacy_extract) == 0 && matches("legacy-output/legacy", "hello"), "legacy manifest compatibility");
    check(make_special_archive("legacy-name.tar", 6) == 0 && run(legacy_name_verify) == 0 && run(legacy_name_extract) == 0 && matches("legacy-name-output/.vault-manifest-v2", "hello"), "legacy filenames remain valid");
    check(make_special_archive("legacy-link.tar", 5) == 0 && run(legacy_link_verify) == 2 && run(legacy_link_extract) == 2 && access("legacy-link-output", F_OK) != 0, "legacy manifest rejects symlinks");
    check(make_special_archive("conflict.tar", 1) == 0 && run(conflict_extract) == 2 && access("conflict-output", F_OK) != 0, "symlink ancestor rejected before extraction");
    check(unlink("conflict.tar") == 0 && make_special_archive("conflict.tar", 2) == 0 && run(conflict_extract) == 2 && access("conflict-output", F_OK) != 0, "symlink ancestor rejected in reverse order");
    check(make_special_archive("mismatch.tar", 3) == 0 && run(mismatch_verify) == 1 && run(mismatch_extract) == 1 && access("mismatch-output", F_OK) != 0, "member type mismatch rejected");
    check(unlink("mismatch.tar") == 0 && make_special_archive("mismatch.tar", 4) == 0 && run(mismatch_verify) == 1 && run(mismatch_extract) == 1 && access("mismatch-output", F_OK) != 0, "changed symlink target rejected");
    check(tamper("archive.tar", "a distinct payload\n") == 0 && run(verify) == 1 && run(corrupt_extract) == 1 && access("bad-output", F_OK) != 0, "tamper rejected before destination creation");
    check(make_bad_archive("unsafe.tar", "../escape", 0) == 0 && run(unsafe_extract) == 2 && access("unsafe-output", F_OK) != 0, "parent traversal rejected before extraction");
    check(unlink("unsafe.tar") == 0 && make_bad_archive("unsafe.tar", "/absolute", 0) == 0 && run(unsafe_extract) == 2 && access("unsafe-output", F_OK) != 0, "absolute path rejected");
    check(unlink("unsafe.tar") == 0 && make_bad_archive("unsafe.tar", "link", 1) == 0 && run(unsafe_extract) == 2 && access("unsafe-output", F_OK) != 0, "symlink archive without manifest rejected");
    if(chdir(original) != 0 || nftw(temp, remove_entry, 32, FTW_DEPTH | FTW_PHYS) != 0) { fprintf(stderr, "vault check: cleanup failed\n"); failures++; }
    if(failures) { fprintf(stderr, "%d vault check(s) failed\n", failures); return(1); }
    puts("Vault checks passed."); return(0);
}

int run(char *const args[])
{
    return(run_output(args, NULL));
}

int run_output(char *const args[], const char *path)
{
    pid_t pid = fork();
    int fd, errfd, status;

    if(pid < 0) { return(-1); }
    if(pid == 0) {
        fd = open(path != NULL ? path : "/dev/null", O_WRONLY | (path != NULL ? O_CREAT | O_TRUNC : 0), 0600);
        errfd = open("/dev/null", O_WRONLY);
        if(fd < 0 || errfd < 0 || dup2(fd, STDOUT_FILENO) < 0 || dup2(errfd, STDERR_FILENO) < 0) { _exit(127); }
        close(fd); close(errfd); execv(binary, args); _exit(127);
    }
    while(waitpid(pid, &status, 0) < 0) { if(errno != EINTR) { return(-1); } }
    return(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

int write_file(const char *path, const char *content)
{
    FILE *file = fopen(path, "wb");
    int failed;

    if(file == NULL) { return(1); }
    failed = fwrite(content, 1, strlen(content), file) != strlen(content);
    if(fclose(file) != 0) { failed = 1; }
    return(failed);
}

int matches(const char *path, const char *content)
{
    FILE *file = fopen(path, "rb");
    char buffer[512];
    size_t count;
    int result;

    if(file == NULL) { return(0); }
    count = fread(buffer, 1, sizeof(buffer), file);
    result = !ferror(file) && count == strlen(content) && memcmp(buffer, content, count) == 0;
    fclose(file); return(result);
}

int file_contains(const char *path, const char *needle)
{
    FILE *file = fopen(path, "rb");
    char buffer[8192];
    size_t count;

    if(file == NULL) { return(0); }
    count = fread(buffer, 1, sizeof(buffer) - 1, file);
    buffer[count] = '\0';
    fclose(file);
    return(strstr(buffer, needle) != NULL);
}

int same_link(const char *path, const char *target)
{
    char buffer[512];
    ssize_t length = readlink(path, buffer, sizeof(buffer));

    return(length >= 0 && (size_t)length == strlen(target) && memcmp(buffer, target, (size_t)length) == 0);
}

int archive_entry_add(struct archive *archive, const char *name, int type, const char *target, const char *data, size_t size)
{
    struct archive_entry *entry = archive_entry_new();
    int result = 1;

    if(entry == NULL) { return(1); }
    archive_entry_set_pathname(entry, name); archive_entry_set_filetype(entry, type);
    archive_entry_set_perm(entry, 0600); archive_entry_set_size(entry, (la_int64_t)size);
    if(target != NULL) { archive_entry_set_symlink(entry, target); }
    if(archive_write_header(archive, entry) == ARCHIVE_OK && (size == 0 || archive_write_data(archive, data, size) == (la_ssize_t)size)) { result = 0; }
    archive_entry_free(entry); return(result);
}

int make_special_archive(const char *path, int mode)
{
    const char *link_hash = "e28b700f2449d902a77c46549f66fa06dc5428009311e2c4ee92fe827e9e6441";
    const char *evil_hash = "b5c1fb2efc6d6b4674c2fdcc48ce01b43a3b7c03763c0c3355de0099ee0f8c73";
    const char *hello_hash = "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";
    struct archive *archive = archive_write_new();
    char manifest[512];
    size_t length = 0;
    int written, result = 1;

    if(archive == NULL) { return(1); }
    if(archive_write_set_format_pax(archive) != ARCHIVE_OK || archive_write_open_filename(archive, path) != ARCHIVE_OK) { archive_write_free(archive); return(1); }
    if(mode != 0 && mode != 5 && mode != 6) { memcpy(manifest, "VAULT2\0", 7); length = 7; }
    if(mode == 0 || mode == 6) {
        const char *name = mode == 0 ? "legacy" : ".vault-manifest-v2";
        if(archive_entry_add(archive, name, AE_IFREG, NULL, "hello", 5) != 0) { goto done; }
        written = snprintf(manifest, sizeof(manifest), "%s %s", hello_hash, name);
        length = (size_t)written + 1;
    }
    else if(mode == 5) {
        if(archive_entry_add(archive, "link", AE_IFLNK, "hello", NULL, 0) != 0) { goto done; }
        written = snprintf(manifest, sizeof(manifest), "%s link", hello_hash); length = (size_t)written + 1;
    }
    else if(mode == 1 || mode == 2) {
        if(mode == 1 && archive_entry_add(archive, "jump", AE_IFLNK, "../../outside", NULL, 0) != 0) { goto done; }
        if(archive_entry_add(archive, "jump/pwn", AE_IFREG, NULL, "evil", 4) != 0) { goto done; }
        if(mode == 2 && archive_entry_add(archive, "jump", AE_IFLNK, "../../outside", NULL, 0) != 0) { goto done; }
        if(mode == 1) {
            written = snprintf(manifest + length, sizeof(manifest) - length, "L %s jump", link_hash); length += (size_t)written + 1;
            written = snprintf(manifest + length, sizeof(manifest) - length, "F %s jump/pwn", evil_hash); length += (size_t)written + 1;
        }
        else {
            written = snprintf(manifest + length, sizeof(manifest) - length, "F %s jump/pwn", evil_hash); length += (size_t)written + 1;
            written = snprintf(manifest + length, sizeof(manifest) - length, "L %s jump", link_hash); length += (size_t)written + 1;
        }
    }
    else {
        if(archive_entry_add(archive, "link", AE_IFLNK, mode == 3 ? "hello" : "changed", NULL, 0) != 0) { goto done; }
        written = snprintf(manifest + length, sizeof(manifest) - length, "%c %s link", mode == 3 ? 'F' : 'L', hello_hash); length += (size_t)written + 1;
    }
    if(archive_entry_add(archive, ".vault-manifest", AE_IFREG, NULL, manifest, length) == 0 && archive_write_close(archive) == ARCHIVE_OK) { result = 0; }
done:
    archive_write_free(archive); return(result);
}

int tamper(const char *path, const char *needle)
{
    FILE *file = fopen(path, "r+b");
    char *buffer;
    long length, offset;
    int result = 1;

    if(file == NULL) { return(1); }
    if(fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0) { fclose(file); return(1); }
    buffer = malloc((size_t)length);
    if(buffer == NULL) { fclose(file); return(1); }
    if(fread(buffer, 1, (size_t)length, file) == (size_t)length) {
        for(offset = 0; offset + (long)strlen(needle) <= length; offset++) {
            if(memcmp(buffer + offset, needle, strlen(needle)) == 0) { if(fseek(file, offset, SEEK_SET) == 0 && fputc('X', file) != EOF) { result = 0; } break; }
        }
    }
    free(buffer); if(fclose(file) != 0) { result = 1; } return(result);
}

int make_bad_archive(const char *path, const char *name, int link)
{
    struct archive *archive = archive_write_new();
    struct archive_entry *entry;
    int result = 1;

    if(archive == NULL) { return(1); }
    if(archive_write_set_format_pax_restricted(archive) != ARCHIVE_OK || archive_write_open_filename(archive, path) != ARCHIVE_OK) { archive_write_free(archive); return(1); }
    entry = archive_entry_new();
    if(entry != NULL) {
        archive_entry_set_pathname(entry, name);
        archive_entry_set_filetype(entry, link ? AE_IFLNK : AE_IFREG);
        archive_entry_set_perm(entry, 0600); archive_entry_set_size(entry, 0);
        if(link) { archive_entry_set_symlink(entry, "../../outside"); }
        if(archive_write_header(archive, entry) == ARCHIVE_OK && archive_write_close(archive) == ARCHIVE_OK) { result = 0; }
        archive_entry_free(entry);
    }
    archive_write_free(archive); return(result);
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
