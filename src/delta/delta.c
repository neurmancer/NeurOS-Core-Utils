#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)
#endif

struct options {
    int recursive;
    int verify;
    int dry;
    int terminal;
    int merge;
    int skip_existing;
    int show_progress;
    int totals_known;
    uintmax_t total_files;
    uintmax_t total_bytes;
    uintmax_t files_done;
    uintmax_t bytes_done;
    uintmax_t skipped;
    struct timespec last_progress;
    int have_destination;
    dev_t destination_device;
    ino_t destination_inode;
};

struct ancestor {
    dev_t device;
    ino_t inode;
    const struct ancestor *parent;
};

struct paths {
    char *parent;
    char *name;
};

void usage(FILE *out);
int split_path(const char *path, struct paths *parts);
void free_path(struct paths *parts);
char *join_path(const char *directory, const char *name);
int destination_inside(int parent, const struct stat *source);
int copy_entry(int source_parent, const char *source_name, int destination_parent, const char *destination_name, const char *source_path, const char *destination_path, struct options *options, const struct ancestor *ancestors);
int copy_directory(int source_parent, const char *source_name, int destination_parent, const char *destination_name, const char *source_path, const char *destination_path, const struct stat *info, const struct stat *existing, struct options *options, const struct ancestor *ancestors);
int copy_file(int source_parent, const char *source_name, int destination_parent, const char *destination_name, const char *source_path, const char *destination_path, const struct stat *info, struct options *options);
int copy_link(int source_parent, const char *source_name, int destination_parent, const char *destination_name, const char *source_path, const char *destination_path, const struct stat *info, struct options *options);
int count_tree(int parent, const char *name, struct options *options, const struct ancestor *ancestors);
void progress(struct options *options, int force, const char *state);
int compare_files(int source, int destination);
int unchanged(const struct stat *before, const struct stat *after);
void report_error(const char *path, int error);
void print_path(FILE *out, const char *path);

int main(int argc, char **argv)
{
    static const struct option long_options[] = {
        {"dry-run", no_argument, NULL, 'n'},
        {"verify", no_argument, NULL, 'v'},
        {"recursive", no_argument, NULL, 'r'},
        {"merge", no_argument, NULL, 256},
        {"skip-existing", no_argument, NULL, 257},
        {"progress", no_argument, NULL, 258},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    struct options options = {0};
    struct paths source_parts = {0}, destination_parts = {0};
    struct stat info, destination_info;
    const char *operation, *source, *destination;
    int option, result = 1, source_parent = -1, destination_parent = -1, inside, scan_needed = 1;

    while((option = getopt_long(argc, argv, "+nvrRh", long_options, NULL)) != -1) {
        if(option == 'h') { usage(stdout); return(fflush(stdout) == EOF ? 1 : 0); }
        if(option == 'n') { options.dry = 1; }
        else if(option == 'v') { options.verify = 1; }
        else if(option == 'r' || option == 'R') { options.recursive = 1; }
        else if(option == 256) { options.merge = 1; }
        else if(option == 257) { options.skip_existing = 1; }
        else if(option == 258) { options.show_progress = 1; }
        else { usage(stderr); return(2); }
    }
    if(argc - optind != 3) { usage(stderr); return(2); }
    operation = argv[optind]; source = argv[optind + 1]; destination = argv[optind + 2];
    if((strcmp(operation, "copy") != 0 && strcmp(operation, "move") != 0) || (strcmp(operation, "move") == 0 && (options.verify || options.recursive || options.merge || options.skip_existing || options.show_progress)) || (options.dry && options.show_progress)) { usage(stderr); return(2); }
    options.terminal = isatty(STDERR_FILENO);
    if(!options.dry && options.terminal && strcmp(operation, "copy") == 0) { options.show_progress = 1; }
    if(split_path(source, &source_parts) != 0 || split_path(destination, &destination_parts) != 0) { fprintf(stderr, "delta: invalid path or out of memory\n"); goto done; }
    source_parent = open(source_parts.parent, O_PATH | O_DIRECTORY | O_CLOEXEC);
    if(source_parent < 0) { report_error(source, errno); goto done; }
    destination_parent = open(destination_parts.parent, O_PATH | O_DIRECTORY | O_CLOEXEC);
    if(destination_parent < 0) { report_error(destination, errno); goto done; }
    if(fstatat(source_parent, source_parts.name, &info, AT_SYMLINK_NOFOLLOW) != 0) { report_error(source, errno); goto done; }
    if(strcmp(operation, "move") == 0) {
        if(fstatat(destination_parent, destination_parts.name, &info, AT_SYMLINK_NOFOLLOW) == 0) { fprintf(stderr, "delta: destination already exists: "); print_path(stderr, destination); fputc('\n', stderr); goto done; }
        if(errno != ENOENT) { report_error(destination, errno); goto done; }
        if(options.dry) { fputs("Would move ", stdout); print_path(stdout, source); fputs(" -> ", stdout); print_path(stdout, destination); putchar('\n'); result = 0; }
        else if(syscall(SYS_renameat2, source_parent, source_parts.name, destination_parent, destination_parts.name, RENAME_NOREPLACE) != 0) { fprintf(stderr, "delta: move failed: %s\n", strerror(errno)); }
        else { result = 0; }
        goto done;
    }
    if(S_ISDIR(info.st_mode)) {
        if(!options.recursive) { fprintf(stderr, "delta: use --recursive to copy a directory\n"); goto done; }
        inside = destination_inside(destination_parent, &info);
        if(inside < 0) { report_error(destination, errno); goto done; }
        if(inside) { fprintf(stderr, "delta: destination is inside the source directory\n"); goto done; }
    }
    if(options.show_progress) {
        if(fstatat(destination_parent, destination_parts.name, &destination_info, AT_SYMLINK_NOFOLLOW) == 0) {
            if(!options.merge || !S_ISDIR(info.st_mode) || !S_ISDIR(destination_info.st_mode) || (info.st_dev == destination_info.st_dev && info.st_ino == destination_info.st_ino)) { scan_needed = 0; }
        }
        else if(errno != ENOENT) { report_error(destination, errno); goto done; }
        if(scan_needed) {
            fputs("delta: scanning source for progress estimates...\n", stderr);
            options.totals_known = count_tree(source_parent, source_parts.name, &options, NULL) == 0;
            if(!options.totals_known) { options.total_files = 0; options.total_bytes = 0; }
        }
        progress(&options, 1, "copying");
    }
    result = copy_entry(source_parent, source_parts.name, destination_parent, destination_parts.name, source, destination, &options, NULL);
    if(options.show_progress) { progress(&options, 1, result ? "incomplete" : "finished"); }
done:
    if(source_parent >= 0) { close(source_parent); }
    if(destination_parent >= 0) { close(destination_parent); }
    free_path(&source_parts); free_path(&destination_parts);
    if(fflush(stdout) == EOF) { fprintf(stderr, "delta: output: %s\n", strerror(errno)); return(1); }
    return(result);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: delta [OPTION]... copy SOURCE DESTINATION\n       delta [OPTION]... move SOURCE DESTINATION\n\n");
    fprintf(out, "Copy files and directories or move an entry without replacing a destination.\n");
    fprintf(out, "  -r, -R, --recursive  copy directories recursively\n");
    fprintf(out, "      --merge          merge into existing directories, without overwriting\n");
    fprintf(out, "      --skip-existing  skip conflicting entries rather than failing\n");
    fprintf(out, "      --progress       show overall progress on standard error\n");
    fprintf(out, "  -n, --dry-run        preview the copy or move without changing files\n");
    fprintf(out, "  -v, --verify         compare regular file contents after copying\n");
    fprintf(out, "  -h, --help           show this help\n");
}

int split_path(const char *path, struct paths *parts)
{
    char *copy, *slash;
    size_t length;

    if(path[0] == '\0') { return(1); }
    copy = strdup(path);
    if(copy == NULL) { return(1); }
    length = strlen(copy);
    while(length > 1 && copy[length - 1] == '/') { copy[--length] = '\0'; }
    slash = strrchr(copy, '/');
    if(slash == NULL) { parts->parent = strdup("."); parts->name = strdup(copy); }
    else if(slash == copy && slash[1] == '\0') { parts->parent = strdup("/"); parts->name = strdup("."); }
    else {
        parts->name = strdup(slash + 1);
        if(slash == copy) { parts->parent = strdup("/"); }
        else { *slash = '\0'; parts->parent = strdup(copy); }
    }
    free(copy);
    return(parts->parent == NULL || parts->name == NULL);
}

void free_path(struct paths *parts)
{
    free(parts->parent); free(parts->name);
}

char *join_path(const char *directory, const char *name)
{
    size_t a = strlen(directory), b = strlen(name);
    char *result;

    if(a > SIZE_MAX - b - 2) { errno = ENOMEM; return(NULL); }
    result = malloc(a + b + 2);
    if(result != NULL) { memcpy(result, directory, a); result[a] = '/'; memcpy(result + a + 1, name, b + 1); }
    return(result);
}

int destination_inside(int parent, const struct stat *source)
{
    struct stat current, next;
    int fd, up, error;

    fd = fcntl(parent, F_DUPFD_CLOEXEC, 0);
    if(fd < 0) { return(-1); }
    for(;;) {
        if(fstat(fd, &current) != 0) { error = errno; close(fd); errno = error; return(-1); }
        if(current.st_dev == source->st_dev && current.st_ino == source->st_ino) { close(fd); return(1); }
        up = openat(fd, "..", O_PATH | O_DIRECTORY | O_CLOEXEC);
        if(up < 0) { error = errno; close(fd); errno = error; return(-1); }
        if(fstat(up, &next) != 0) { error = errno; close(up); close(fd); errno = error; return(-1); }
        if(current.st_dev == next.st_dev && current.st_ino == next.st_ino) { close(up); close(fd); return(0); }
        close(fd); fd = up;
    }
}

int copy_entry(int source_parent, const char *source_name, int destination_parent, const char *destination_name, const char *source_path, const char *destination_path, struct options *options, const struct ancestor *ancestors)
{
    struct stat info, existing;
    int present = 0, merge = 0;

    if(fstatat(source_parent, source_name, &info, AT_SYMLINK_NOFOLLOW) != 0) { report_error(source_path, errno); return(1); }
    if(S_ISDIR(info.st_mode) && !options->recursive) { fprintf(stderr, "delta: use --recursive to copy a directory\n"); return(1); }
    if(!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode) && !S_ISLNK(info.st_mode)) { fprintf(stderr, "delta: unsupported file type: "); print_path(stderr, source_path); fputc('\n', stderr); return(1); }
    if(destination_parent >= 0) {
        if(fstatat(destination_parent, destination_name, &existing, AT_SYMLINK_NOFOLLOW) == 0) { present = 1; }
        else if(errno != ENOENT) { report_error(destination_path, errno); return(1); }
    }
    if(present) {
        if(info.st_dev == existing.st_dev && info.st_ino == existing.st_ino) { fprintf(stderr, "delta: source and destination are the same: "); print_path(stderr, destination_path); fputc('\n', stderr); return(1); }
        merge = options->merge && S_ISDIR(info.st_mode) && S_ISDIR(existing.st_mode);
        if(!merge) {
            if(options->skip_existing) {
                options->skipped++;
                if(options->dry) { fputs("Would skip ", stdout); print_path(stdout, destination_path); putchar('\n'); }
                else { fputs("delta: skipped existing: ", stderr); print_path(stderr, destination_path); fputc('\n', stderr); }
                if(options->show_progress) { progress(options, 0, "copying"); }
                return(0);
            }
            fprintf(stderr, "delta: destination already exists: "); print_path(stderr, destination_path); fputc('\n', stderr); return(1);
        }
    }
    if(options->dry) { fputs(merge ? "Would merge " : "Would copy ", stdout); print_path(stdout, source_path); fputs(" -> ", stdout); print_path(stdout, destination_path); putchar('\n'); }
    if(S_ISDIR(info.st_mode)) { return(copy_directory(source_parent, source_name, destination_parent, destination_name, source_path, destination_path, &info, merge ? &existing : NULL, options, ancestors)); }
    if(S_ISLNK(info.st_mode)) { return(copy_link(source_parent, source_name, destination_parent, destination_name, source_path, destination_path, &info, options)); }
    return(copy_file(source_parent, source_name, destination_parent, destination_name, source_path, destination_path, &info, options));
}

int copy_directory(int source_parent, const char *source_name, int destination_parent, const char *destination_name, const char *source_path, const char *destination_path, const struct stat *info, const struct stat *existing, struct options *options, const struct ancestor *ancestors)
{
    int source_fd, destination_fd = -1, failed = 0, error;
    struct stat current, target, after;
    struct timespec times[2];
    struct ancestor ancestor;
    const struct ancestor *item;
    struct dirent *entry;
    DIR *directory;
    char *source_child, *destination_child;
    mode_t mask;

    source_fd = openat(source_parent, source_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if(source_fd < 0) { report_error(source_path, errno); return(1); }
    if(fstat(source_fd, &current) != 0) { error = errno; close(source_fd); report_error(source_path, error); return(1); }
    if(current.st_dev != info->st_dev || current.st_ino != info->st_ino) { close(source_fd); report_error(source_path, EBUSY); return(1); }
    if(options->have_destination && current.st_dev == options->destination_device && current.st_ino == options->destination_inode) { close(source_fd); fprintf(stderr, "delta: source traversal reached destination\n"); return(1); }
    for(item = ancestors; item != NULL; item = item->parent) {
        if(item->device == current.st_dev && item->inode == current.st_ino) { close(source_fd); fprintf(stderr, "delta: directory cycle: "); print_path(stderr, source_path); fputc('\n', stderr); return(1); }
    }
    ancestor.device = current.st_dev; ancestor.inode = current.st_ino; ancestor.parent = ancestors;
    directory = fdopendir(source_fd);
    if(directory == NULL) { error = errno; close(source_fd); report_error(source_path, error); return(1); }
    if(existing != NULL) {
        if(existing->st_dev == current.st_dev && existing->st_ino == current.st_ino) { closedir(directory); fprintf(stderr, "delta: source and destination are the same directory\n"); return(1); }
        for(item = ancestors; item != NULL; item = item->parent) {
            if(item->device == existing->st_dev && item->inode == existing->st_ino) { closedir(directory); fprintf(stderr, "delta: destination is inside the source traversal\n"); return(1); }
        }
        destination_fd = openat(destination_parent, destination_name, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if(destination_fd < 0) { error = errno; closedir(directory); report_error(destination_path, error); return(1); }
        if(fstat(destination_fd, &target) != 0) { error = errno; close(destination_fd); closedir(directory); report_error(destination_path, error); return(1); }
        if(target.st_dev != existing->st_dev || target.st_ino != existing->st_ino) { close(destination_fd); closedir(directory); report_error(destination_path, EBUSY); return(1); }
    }
    else if(!options->dry) {
        mask = umask(0);
        error = mkdirat(destination_parent, destination_name, 0700);
        if(error != 0) { error = errno; umask(mask); closedir(directory); report_error(destination_path, error); return(1); }
        umask(mask);
        destination_fd = openat(destination_parent, destination_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if(destination_fd < 0) { error = errno; closedir(directory); report_error(destination_path, error); return(1); }
        if(fstat(destination_fd, &target) != 0) { error = errno; close(destination_fd); closedir(directory); report_error(destination_path, error); return(1); }
    }
    if(destination_fd >= 0 && !options->have_destination) { options->have_destination = 1; options->destination_device = target.st_dev; options->destination_inode = target.st_ino; }
    for(;;) {
        errno = 0; entry = readdir(directory);
        if(entry == NULL) { if(errno != 0) { report_error(source_path, errno); failed = 1; } break; }
        if(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) { continue; }
        source_child = join_path(source_path, entry->d_name); destination_child = join_path(destination_path, entry->d_name);
        if(source_child == NULL || destination_child == NULL) { free(source_child); free(destination_child); report_error(source_path, ENOMEM); failed = 1; break; }
        if(copy_entry(source_fd, entry->d_name, destination_fd, entry->d_name, source_child, destination_child, options, &ancestor) != 0) { failed = 1; }
        free(source_child); free(destination_child);
    }
    if(fstat(source_fd, &after) != 0) { report_error(source_path, errno); failed = 1; }
    else if(!unchanged(&current, &after)) { report_error(source_path, EBUSY); failed = 1; }
    if(!options->dry && existing == NULL && destination_fd >= 0) {
        if(fchmod(destination_fd, current.st_mode & 0777) != 0) { report_error(destination_path, errno); failed = 1; }
        times[0] = current.st_atim; times[1] = current.st_mtim;
        if(futimens(destination_fd, times) != 0) { report_error(destination_path, errno); failed = 1; }
    }
    if(destination_fd >= 0 && close(destination_fd) != 0) { report_error(destination_path, errno); failed = 1; }
    if(closedir(directory) != 0) { report_error(source_path, errno); failed = 1; }
    return(failed);
}

int copy_file(int source_parent, const char *source_name, int destination_parent, const char *destination_name, const char *source_path, const char *destination_path, const struct stat *info, struct options *options)
{
    int in, out = -1, error = 0;
    struct stat before, after;
    struct timespec times[2];
    char buffer[65536];
    ssize_t got, written, offset;
    uintmax_t copied = 0;

    in = openat(source_parent, source_name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if(in < 0) { report_error(source_path, errno); return(1); }
    if(fstat(in, &before) != 0) { error = errno; goto done; }
    if(!S_ISREG(before.st_mode) || before.st_dev != info->st_dev || before.st_ino != info->st_ino) { error = EBUSY; goto done; }
    if(options->dry) { goto done; }
    out = openat(destination_parent, destination_name, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if(out < 0) { error = errno; report_error(destination_path, error); close(in); return(1); }
    while((got = read(in, buffer, sizeof(buffer))) != 0) {
        if(got < 0) { if(errno == EINTR) { continue; } error = errno; break; }
        offset = 0;
        while(offset < got) {
            written = write(out, buffer + offset, (size_t)(got - offset));
            if(written < 0 && errno == EINTR) { continue; }
            if(written <= 0) { error = written == 0 ? EIO : errno; break; }
            offset += written; copied += (uintmax_t)written;
            if(options->show_progress) {
                if(options->bytes_done <= UINTMAX_MAX - (uintmax_t)written) { options->bytes_done += (uintmax_t)written; }
                else { options->bytes_done = UINTMAX_MAX; }
                progress(options, 0, "copying");
            }
        }
        if(error) { break; }
    }
    if(!error && fstat(in, &after) != 0) { error = errno; }
    if(!error && (!unchanged(&before, &after) || copied != (uintmax_t)before.st_size)) { error = EBUSY; }
    if(!error && options->verify && compare_files(in, out) != 0) { error = errno; }
    if(!error && options->verify && fstat(in, &after) != 0) { error = errno; }
    if(!error && options->verify && !unchanged(&before, &after)) { error = EBUSY; }
    if(!error && fchmod(out, before.st_mode & 0777) != 0) { error = errno; }
    times[0] = before.st_atim; times[1] = before.st_mtim;
    if(!error && futimens(out, times) != 0) { error = errno; }
done:
    if(out >= 0 && close(out) != 0 && !error) { error = errno; }
    if(close(in) != 0 && !error) { error = errno; }
    if(!error && !options->dry) { options->files_done++; if(options->show_progress) { progress(options, 0, "copying"); } }
    if(error) { report_error(source_path, error); if(out >= 0) { fprintf(stderr, "delta: destination may be incomplete: "); print_path(stderr, destination_path); fputc('\n', stderr); } return(1); }
    return(0);
}

int copy_link(int source_parent, const char *source_name, int destination_parent, const char *destination_name, const char *source_path, const char *destination_path, const struct stat *info, struct options *options)
{
    size_t capacity = 128;
    char *target;
    ssize_t length;
    struct stat after;
    struct timespec times[2];
    int error;

    for(;;) {
        if(capacity > SIZE_MAX / 2) { report_error(source_path, ENOMEM); return(1); }
        target = malloc(capacity + 1);
        if(target == NULL) { report_error(source_path, ENOMEM); return(1); }
        length = readlinkat(source_parent, source_name, target, capacity);
        if(length < 0) { error = errno; free(target); report_error(source_path, error); return(1); }
        if((size_t)length < capacity) { target[length] = '\0'; break; }
        free(target); capacity *= 2;
    }
    if(fstatat(source_parent, source_name, &after, AT_SYMLINK_NOFOLLOW) != 0) { error = errno; free(target); report_error(source_path, error); return(1); }
    if(!unchanged(info, &after)) { free(target); report_error(source_path, EBUSY); return(1); }
    if(!options->dry) {
        if(symlinkat(target, destination_parent, destination_name) != 0) { error = errno; free(target); report_error(destination_path, error); return(1); }
        times[0] = info->st_atim; times[1] = info->st_mtim;
        if(utimensat(destination_parent, destination_name, times, AT_SYMLINK_NOFOLLOW) != 0) { error = errno; free(target); report_error(destination_path, error); return(1); }
    }
    free(target); return(0);
}

int count_tree(int parent, const char *name, struct options *options, const struct ancestor *ancestors)
{
    struct stat info, opened;
    struct ancestor ancestor;
    const struct ancestor *item;
    struct dirent *entry;
    DIR *directory;
    int fd, failed = 0;

    progress(options, 0, "scanning");
    if(fstatat(parent, name, &info, AT_SYMLINK_NOFOLLOW) != 0) { return(1); }
    if(S_ISREG(info.st_mode)) {
        if(info.st_size < 0 || options->total_files == UINTMAX_MAX || options->total_bytes > UINTMAX_MAX - (uintmax_t)info.st_size) { return(1); }
        options->total_files++; options->total_bytes += (uintmax_t)info.st_size;
        progress(options, 0, "scanning");
        return(0);
    }
    if(!S_ISDIR(info.st_mode)) { return(0); }
    for(item = ancestors; item != NULL; item = item->parent) {
        if(item->device == info.st_dev && item->inode == info.st_ino) { return(1); }
    }
    fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if(fd < 0) { return(1); }
    if(fstat(fd, &opened) != 0 || opened.st_dev != info.st_dev || opened.st_ino != info.st_ino) { close(fd); return(1); }
    directory = fdopendir(fd);
    if(directory == NULL) { close(fd); return(1); }
    ancestor.device = info.st_dev; ancestor.inode = info.st_ino; ancestor.parent = ancestors;
    for(;;) {
        errno = 0; entry = readdir(directory);
        if(entry == NULL) { if(errno != 0) { failed = 1; } break; }
        if(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) { continue; }
        if(count_tree(fd, entry->d_name, options, &ancestor) != 0) { failed = 1; break; }
    }
    if(closedir(directory) != 0) { failed = 1; }
    return(failed);
}

void progress(struct options *options, int force, const char *state)
{
    struct timespec now;
    double elapsed;

    if(clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        elapsed = (double)(now.tv_sec - options->last_progress.tv_sec) + (double)(now.tv_nsec - options->last_progress.tv_nsec) / 1000000000.0;
        if(!force && elapsed < 1.0) { return; }
        options->last_progress = now;
    }
    else if(!force) { return; }
    if(strcmp(state, "scanning") == 0) {
        fprintf(stderr, "delta: scanning | %" PRIuMAX " files, %" PRIuMAX " bytes found\n", options->total_files, options->total_bytes);
    }
    else if(options->totals_known) {
        fprintf(stderr, "delta: %s | files %" PRIuMAX "/~%" PRIuMAX " | bytes %" PRIuMAX "/~%" PRIuMAX " | skipped %" PRIuMAX "\n", state, options->files_done, options->total_files, options->bytes_done, options->total_bytes, options->skipped);
    }
    else {
        fprintf(stderr, "delta: %s | files %" PRIuMAX " | bytes %" PRIuMAX " | skipped %" PRIuMAX " | totals unavailable\n", state, options->files_done, options->bytes_done, options->skipped);
    }
}

int compare_files(int source, int destination)
{
    char a[65536], b[65536];
    ssize_t na, nb;
    size_t i;
    off_t offset = 0;

    for(;;) {
        na = pread(source, a, sizeof(a), offset);
        if(na < 0 && errno == EINTR) { continue; }
        if(na < 0) { return(1); }
        i = 0;
        while(i < (size_t)na) {
            nb = pread(destination, b + i, (size_t)na - i, offset + (off_t)i);
            if(nb < 0 && errno == EINTR) { continue; }
            if(nb <= 0) { if(nb == 0) { errno = EIO; } return(1); }
            i += (size_t)nb;
        }
        if(memcmp(a, b, (size_t)na) != 0) { errno = EIO; return(1); }
        offset += na;
        if(na == 0) { break; }
    }
    do { nb = pread(destination, b, 1, offset); } while(nb < 0 && errno == EINTR);
    if(nb != 0) { if(nb > 0) { errno = EIO; } return(1); }
    return(0);
}

int unchanged(const struct stat *before, const struct stat *after)
{
    return(before->st_dev == after->st_dev && before->st_ino == after->st_ino && before->st_size == after->st_size && before->st_mtim.tv_sec == after->st_mtim.tv_sec && before->st_mtim.tv_nsec == after->st_mtim.tv_nsec && before->st_ctim.tv_sec == after->st_ctim.tv_sec && before->st_ctim.tv_nsec == after->st_ctim.tv_nsec);
}

void report_error(const char *path, int error)
{
    fprintf(stderr, "delta: "); print_path(stderr, path); fprintf(stderr, ": %s\n", strerror(error));
}

void print_path(FILE *out, const char *path)
{
    const unsigned char *p = (const unsigned char *)path;

    while(*p) {
        if(*p < 32 || *p >= 127 || *p == '\\') { fprintf(out, "\\x%02X", *p); }
        else { fputc(*p, out); }
        p++;
    }
}
