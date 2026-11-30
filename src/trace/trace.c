#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <getopt.h>
#include <inttypes.h>
#include <locale.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

struct options {
    const char *name;
    const char *exclude;
    char type;
    uintmax_t min_size;
    uintmax_t max_size;
    uintmax_t min_age;
    uintmax_t max_age;
    uintmax_t min_depth;
    uintmax_t max_depth;
    int has_min_size;
    int has_max_size;
    int has_min_age;
    int has_max_age;
    int has_min_depth;
    int has_max_depth;
    int one_file_system;
    int follow;
    int zero;
    int terminal;
    time_t now;
};

struct ancestor {
    dev_t device;
    ino_t inode;
    const struct ancestor *parent;
};

void usage(FILE *stream);
int parse_options(int argc, char **argv, struct options *options, const char **path);
int parse_number(const char *text, uintmax_t *number);
int walk(const char *path, const char *name, const struct ancestor *parent, const struct options *options, uintmax_t depth, dev_t root_device);
int walk_directory(const char *path, const struct ancestor *parent, const struct options *options, uintmax_t depth, dev_t root_device);
int matches(const char *name, const struct stat *info, const struct options *options);
int matches_type(mode_t mode, char type);
char *join_path(const char *directory, const char *name);
char *path_name(const char *path);
void print_path(const char *path, const struct options *options);
void report_error(const char *path, int error);

int main(int argc, char **argv)
{
    struct options options = {0};
    const char *path = ".";
    char *name;
    int result;

    setlocale(LC_CTYPE, "");
    options.terminal = isatty(STDOUT_FILENO);
    result = parse_options(argc, argv, &options, &path);
    if(result != 0) {
        if(result > 0 && fflush(stdout) == EOF) { report_error("output", errno); return(1); }
        return(result < 0 ? 2 : 0);
    }
    options.now = time(NULL);
    if(options.now == (time_t)-1) {
        fprintf(stderr, "trace: cannot read current time\n");
        return(1);
    }
    name = path_name(path);
    if(name == NULL) { report_error(path, ENOMEM); return(1); }
    result = walk(path, name, NULL, &options, 0, 0);
    free(name);
    if(fflush(stdout) == EOF) {
        fprintf(stderr, "trace: output: %s\n", strerror(errno));
        return(1);
    }
    return(result);
}

void usage(FILE *stream)
{
    fprintf(stream, "Usage: trace [OPTION]... [PATH]\n");
    fprintf(stream, "Find paths beneath PATH (default: .), including PATH itself.\n\n");
    fprintf(stream, "  -n, --name PATTERN    match the basename using a shell-style glob\n");
    fprintf(stream, "  -t, --type TYPE       match f (file), d (directory), l (link),\n");
    fprintf(stream, "                        b (block), c (character), p (FIFO), s (socket)\n");
    fprintf(stream, "      --min-size BYTES  size at least BYTES, inclusive\n");
    fprintf(stream, "      --max-size BYTES  size at most BYTES, inclusive\n");
    fprintf(stream, "      --min-age SECONDS modification age at least SECONDS, inclusive\n");
    fprintf(stream, "      --max-age SECONDS modification age at most SECONDS, inclusive\n");
    fprintf(stream, "      --min-depth N     only show paths at depth N or deeper\n");
    fprintf(stream, "      --max-depth N     do not descend beyond depth N\n");
    fprintf(stream, "  -e, --exclude GLOB    skip matching basenames and their subtrees\n");
    fprintf(stream, "  -x, --one-file-system do not descend onto other filesystems\n");
    fprintf(stream, "  -L, --follow          follow symbolic links, detecting directory cycles\n");
    fprintf(stream, "  -0, --zero            end paths with NUL for safe pipelines\n");
    fprintf(stream, "  -h, --help            show this help\n\n");
    fprintf(stream, "Filters are combined. Hidden entries are included. Links are not followed\n");
    fprintf(stream, "by default; with --follow, filters use the target when it exists.\n");
    fprintf(stream, "Dangling links remain links. Age is measured from the start of the search.\n");
    fprintf(stream, "The starting path has depth 0; filesystem boundaries can still be listed.\n");
}

int parse_options(int argc, char **argv, struct options *options, const char **path)
{
    static const struct option long_options[] = {
        {"name", required_argument, NULL, 'n'},
        {"type", required_argument, NULL, 't'},
        {"min-size", required_argument, NULL, 256},
        {"max-size", required_argument, NULL, 257},
        {"min-age", required_argument, NULL, 258},
        {"max-age", required_argument, NULL, 259},
        {"min-depth", required_argument, NULL, 260},
        {"max-depth", required_argument, NULL, 261},
        {"exclude", required_argument, NULL, 'e'},
        {"one-file-system", no_argument, NULL, 'x'},
        {"follow", no_argument, NULL, 'L'},
        {"zero", no_argument, NULL, '0'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    uintmax_t value;
    int flag;

    opterr = 0;
    while((flag = getopt_long(argc, argv, "n:t:e:xL0h", long_options, NULL)) != -1) {
        if(flag == 'n') { options->name = optarg; }
        else if(flag == 't') {
            if(strlen(optarg) != 1 || strchr("fdlbcps", optarg[0]) == NULL) {
                fprintf(stderr, "trace: invalid type: %s\n", optarg);
                return(-1);
            }
            options->type = optarg[0];
        }
        else if(flag == 'e') { options->exclude = optarg; }
        else if(flag == 'x') { options->one_file_system = 1; }
        else if(flag == 'L') { options->follow = 1; }
        else if(flag == '0') { options->zero = 1; }
        else if(flag == 'h') { usage(stdout); return(1); }
        else if(flag >= 256 && flag <= 261) {
            if(parse_number(optarg, &value) != 0) {
                fprintf(stderr, "trace: invalid non-negative integer: %s\n", optarg);
                return(-1);
            }
            if(flag == 256) { options->min_size = value; options->has_min_size = 1; }
            else if(flag == 257) { options->max_size = value; options->has_max_size = 1; }
            else if(flag == 258) { options->min_age = value; options->has_min_age = 1; }
            else if(flag == 259) { options->max_age = value; options->has_max_age = 1; }
            else if(flag == 260) { options->min_depth = value; options->has_min_depth = 1; }
            else { options->max_depth = value; options->has_max_depth = 1; }
        }
        else {
            fprintf(stderr, "trace: invalid option or missing option argument\n");
            fprintf(stderr, "Try 'trace --help' for usage.\n");
            return(-1);
        }
    }
    if(argc - optind > 1) {
        fprintf(stderr, "trace: expected at most one path\n");
        return(-1);
    }
    if(optind < argc) { *path = argv[optind]; }
    if((options->has_min_size && options->has_max_size && options->min_size > options->max_size) ||
       (options->has_min_age && options->has_max_age && options->min_age > options->max_age) ||
       (options->has_min_depth && options->has_max_depth && options->min_depth > options->max_depth)) {
        fprintf(stderr, "trace: minimum cannot exceed maximum\n");
        return(-1);
    }
    return(0);
}

int parse_number(const char *text, uintmax_t *number)
{
    const char *p;
    char *end;
    uintmax_t value;

    if(*text == '\0') { return(-1); }
    for(p = text; *p != '\0'; p++) { if(*p < '0' || *p > '9') { return(-1); } }
    errno = 0;
    value = strtoumax(text, &end, 10);
    if(errno == ERANGE || *end != '\0') { return(-1); }
    *number = value;
    return(0);
}

int walk(const char *path, const char *name, const struct ancestor *parent, const struct options *options, uintmax_t depth, dev_t root_device)
{
    struct stat info;
    struct stat target;
    struct ancestor current;
    const struct ancestor *entry;

    if(options->exclude != NULL && fnmatch(options->exclude, name, 0) == 0) { return(0); }
    if(lstat(path, &info) < 0) { report_error(path, errno); return(1); }
    if(options->follow && S_ISLNK(info.st_mode)) {
        if(stat(path, &target) == 0) { info = target; }
        else if(errno != ENOENT && errno != ENOTDIR) { report_error(path, errno); return(1); }
    }
    if(depth == 0) { root_device = info.st_dev; }
    if((!options->has_min_depth || depth >= options->min_depth) && matches(name, &info, options)) { print_path(path, options); }
    if(!S_ISDIR(info.st_mode) || (options->has_max_depth && depth >= options->max_depth)) { return(0); }
    if(options->one_file_system && info.st_dev != root_device) { return(0); }
    for(entry = parent; entry != NULL; entry = entry->parent) {
        if(entry->device == info.st_dev && entry->inode == info.st_ino) {
            fprintf(stderr, "trace: %s: directory cycle detected\n", path);
            return(1);
        }
    }
    current.device = info.st_dev;
    current.inode = info.st_ino;
    current.parent = parent;
    return(walk_directory(path, &current, options, depth, root_device));
}

int walk_directory(const char *path, const struct ancestor *parent, const struct options *options, uintmax_t depth, dev_t root_device)
{
    DIR *directory;
    struct dirent *entry;
    char *child;
    int result = 0;
    int error;

    directory = opendir(path);
    if(directory == NULL) { report_error(path, errno); return(1); }
    while(1) {
        errno = 0;
        entry = readdir(directory);
        if(entry == NULL) {
            error = errno;
            if(error != 0) { report_error(path, error); result = 1; }
            break;
        }
        if(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) { continue; }
        child = join_path(path, entry->d_name);
        if(child == NULL) { report_error(path, ENOMEM); result = 1; break; }
        if(walk(child, entry->d_name, parent, options, depth + 1, root_device) != 0) { result = 1; }
        free(child);
    }
    if(closedir(directory) < 0) { report_error(path, errno); result = 1; }
    return(result);
}

int matches(const char *name, const struct stat *info, const struct options *options)
{
    long double age;

    if(options->name != NULL && fnmatch(options->name, name, 0) != 0) { return(0); }
    if(options->type != 0 && !matches_type(info->st_mode, options->type)) { return(0); }
    if(options->has_min_size && (info->st_size < 0 || (uintmax_t)info->st_size < options->min_size)) { return(0); }
    if(options->has_max_size && info->st_size >= 0 && (uintmax_t)info->st_size > options->max_size) { return(0); }
    age = (long double)difftime(options->now, info->st_mtime);
    if(options->has_min_age && age < (long double)options->min_age) { return(0); }
    if(options->has_max_age && age > (long double)options->max_age) { return(0); }
    return(1);
}

int matches_type(mode_t mode, char type)
{
    if(type == 'f') { return(S_ISREG(mode)); }
    if(type == 'd') { return(S_ISDIR(mode)); }
    if(type == 'l') { return(S_ISLNK(mode)); }
    if(type == 'b') { return(S_ISBLK(mode)); }
    if(type == 'c') { return(S_ISCHR(mode)); }
    if(type == 'p') { return(S_ISFIFO(mode)); }
    if(type == 's') { return(S_ISSOCK(mode)); }
    return(0);
}

char *join_path(const char *directory, const char *name)
{
    size_t length = strlen(directory);
    size_t name_length = strlen(name);
    int slash = length > 0 && directory[length - 1] != '/';
    char *path;

    if(length > SIZE_MAX - name_length - 2) { return(NULL); }
    path = malloc(length + name_length + (size_t)slash + 1);
    if(path == NULL) { return(NULL); }
    memcpy(path, directory, length);
    if(slash) { path[length++] = '/'; }
    memcpy(path + length, name, name_length + 1);
    return(path);
}

char *path_name(const char *path)
{
    size_t length = strlen(path);
    size_t start;
    char *name;

    while(length > 1 && path[length - 1] == '/') { length--; }
    start = length;
    while(start > 0 && path[start - 1] != '/') { start--; }
    if(start == length && length > 0) { start--; }
    name = malloc(length - start + 1);
    if(name == NULL) { return(NULL); }
    memcpy(name, path + start, length - start);
    name[length - start] = '\0';
    return(name);
}

void print_path(const char *path, const struct options *options)
{
    const char *p = path;
    mbstate_t state = {0};
    wchar_t character;
    size_t length;

    if(options->zero) {
        fwrite(path, 1, strlen(path), stdout);
        putchar('\0');
        return;
    }
    if(!options->terminal) { puts(path); return; }
    while(*p != '\0') {
        length = mbrtowc(&character, p, MB_CUR_MAX, &state);
        if(length == (size_t)-1 || length == (size_t)-2 || !iswprint(character)) {
            printf("\\x%02x", (unsigned char)*p);
            p++;
            memset(&state, 0, sizeof(state));
        }
        else { fwrite(p, 1, length, stdout); p += length; }
    }
    putchar('\n');
}

void report_error(const char *path, int error)
{
    fprintf(stderr, "trace: %s: %s\n", path, strerror(error));
}
