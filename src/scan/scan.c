#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

//Bro...it's just printing the dir wtf are those includes ( - The guy whom included 'em all (Neuro))

struct options {
    int all;
    int long_format;
    int tree;
    int zero;
    int color;
    int terminal;
    int disk_usage;
};

struct usage_ancestor {
    dev_t device;
    ino_t inode;
    const struct usage_ancestor *parent;
};

struct entries {
    char **names;
    size_t count;
    size_t capacity;
};

void usage(FILE *stream);
int parse_options(int argc, char **argv, struct options *options, const char **path);
int inspect(const char *path, struct options *options);
int list_directory(const char *path, const char *prefix, struct options *options);
int print_columns(const char *path, struct entries *entries, struct options *options);
size_t render_name(const char *name, int terminal, int output);
int read_entries(const char *path, struct entries *entries, int all);
void free_entries(struct entries *entries);
int compare_names(const void *left, const void *right);
char *join_path(const char *directory, const char *name);
char *read_link(const char *path, const struct stat *info);
void print_name(const char *name, const struct stat *info, struct options *options);
int print_entry(const char *path, const char *name, const struct stat *info, struct options *options);
int measure_usage(const char *path, const struct stat *info, uintmax_t *total, const struct usage_ancestor *parent);
void print_permissions(mode_t mode);
void report_error(const char *path, int error);

int main(int argc, char **argv)
{
    struct options options = {0, 0, 0, 0, -1, 0, 0};
    const char *path = ".";
    int result;

    setlocale(LC_CTYPE, "");
    options.terminal = isatty(STDOUT_FILENO);
    result = parse_options(argc, argv, &options, &path);
    if(result != 0) { return(result < 0 ? 2 : 0); }
    if(options.color < 0) { options.color = !options.zero && options.terminal && getenv("NO_COLOR") == NULL; }
    if(options.zero && (options.long_format || options.tree || options.color || options.disk_usage)) {
        fprintf(stderr, "scan: --zero cannot be combined with --long, --tree, --disk-usage, or color\n");
        return(2);
    }

    result = inspect(path, &options);
    if(fflush(stdout) == EOF) {
        fprintf(stderr, "scan: output: %s\n", strerror(errno));
        return(1);
    }
    return(result);
}

void usage(FILE *stream)
{
    fprintf(stream, "Usage: scan [OPTION]... [PATH]\n");
    fprintf(stream, "Inspect a directory or file. Directories list their immediate entries.\n\n");
    fprintf(stream, "  -a, --all          include hidden entries (except . and ..)\n");
    fprintf(stream, "  -l, --long         show permissions, size, modification time and link target\n");
    fprintf(stream, "  -t, --tree         show a directory tree; do not follow symbolic links\n");
    fprintf(stream, "  -0, --zero         end paths with NUL for pipelines\n");
    fprintf(stream, "      --disk-usage   show recursive allocated bytes for each entry\n");
    fprintf(stream, "      --color=WHEN   color names: auto, always or never (default: auto)\n");
    fprintf(stream, "  -h, --help         show this help\n\n");
    fprintf(stream, "Interactive directory listings fill rows to fit the terminal.\n");
    fprintf(stream, "Hidden entries are omitted by default. A named symlink is inspected,\n");
    fprintf(stream, "not followed. --zero emits paths and cannot be combined with metadata or tree views.\n");
}

int parse_options(int argc, char **argv, struct options *options, const char **path)
{
    int i;
    int end_options = 0;
    int have_path = 0;
    const char *arg;
    const char *flag;

    for(i = 1; i < argc; i++) {
        arg = argv[i];
        if(!end_options && strcmp(arg, "--") == 0) { end_options = 1; }
        else if(!end_options && (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0)) {
            usage(stdout);
            return(1);
        }
        else if(!end_options && strcmp(arg, "--all") == 0) { options->all = 1; }
        else if(!end_options && strcmp(arg, "--long") == 0) { options->long_format = 1; }
        else if(!end_options && strcmp(arg, "--tree") == 0) { options->tree = 1; }
        else if(!end_options && strcmp(arg, "--zero") == 0) { options->zero = 1; }
        else if(!end_options && strcmp(arg, "--disk-usage") == 0) { options->disk_usage = 1; }
        else if(!end_options && strncmp(arg, "--color=", 8) == 0) {
            if(strcmp(arg + 8, "auto") == 0) { options->color = -1; }
            else if(strcmp(arg + 8, "always") == 0) { options->color = 1; }
            else if(strcmp(arg + 8, "never") == 0) { options->color = 0; }
            else {
                fprintf(stderr, "scan: invalid color mode: %s\n", arg + 8);
                return(-1);
            }
        }
        else if(!end_options && arg[0] == '-' && arg[1] != '\0' && arg[1] != '-') {
            for(flag = arg + 1; *flag != '\0'; flag++) {
                if(*flag == 'a') { options->all = 1; }
                else if(*flag == 'l') { options->long_format = 1; }
                else if(*flag == 't') { options->tree = 1; }
                else if(*flag == '0') { options->zero = 1; }
                else if(*flag == 'h') { usage(stdout); return(1); }
                else {
                    fprintf(stderr, "scan: unknown option: -%c\n", *flag);
                    return(-1);
                }
            }
        }
        else if(!end_options && arg[0] == '-' && arg[1] == '-') {
            fprintf(stderr, "scan: unknown option: %s\n", arg);
            return(-1);
        }
        else if(have_path) {
            fprintf(stderr, "scan: expected at most one path\n");
            return(-1);
        }
        else { *path = arg; have_path = 1; }
    }
    
    
    return(0);
}

int inspect(const char *path, struct options *options)
{
    struct stat info;
    int result = 0;

    if(lstat(path, &info) < 0) {
        report_error(path, errno);
        return(1);
    }
    if(!S_ISDIR(info.st_mode)) { return(print_entry(path, path, &info, options)); }
    if(options->tree) { result = print_entry(path, path, &info, options); }
    if(list_directory(path, "", options) != 0) { result = 1; }
    return(result);
}

int list_directory(const char *path, const char *prefix, struct options *options)
{
    struct entries entries = {NULL, 0, 0};
    struct stat info;
    char *child;
    char *next_prefix;
    size_t i;
    size_t prefix_length;
    int last;
    int result = 0;

    if(read_entries(path, &entries, options->all) != 0) { return(1); }
    if(options->terminal && !options->tree && !options->long_format && !options->zero && !options->disk_usage) {
        result = print_columns(path, &entries, options);
        free_entries(&entries);
        return(result);
    }
    for(i = 0; i < entries.count; i++) {
        child = join_path(path, entries.names[i]);
        if(child == NULL) {
            report_error(path, ENOMEM);
            result = 1;
            break;
        }
        if(lstat(child, &info) < 0) {
            report_error(child, errno);
            free(child);
            result = 1;
            continue;
        }
        last = i + 1 == entries.count;
        if(options->tree) { printf("%s%s", prefix, last ? "`-- " : "|-- "); }
        if(print_entry(child, options->zero ? child : entries.names[i], &info, options) != 0) { result = 1; }
        if(options->tree && S_ISDIR(info.st_mode)) {
            prefix_length = strlen(prefix);
            next_prefix = malloc(prefix_length + 5);
            if(next_prefix == NULL) {
                report_error(child, ENOMEM);
                result = 1;
                free(child);
                break;
            }
            memcpy(next_prefix, prefix, prefix_length);
            memcpy(next_prefix + prefix_length, last ? "    " : "|   ", 5);
            if(list_directory(child, next_prefix, options) != 0) { result = 1; }
            free(next_prefix);
        }
        free(child);
    }
    free_entries(&entries);
    return(result);
}

int print_columns(const char *path, struct entries *entries, struct options *options)
{
    struct winsize window;
    struct stat info;
    size_t terminal_width = 80;
    size_t columns;
    size_t *widths;
    size_t width;
    size_t total;
    size_t i;
    size_t column;
    size_t padding;
    char *child;
    int result = 0;
    int have_info;

    if(entries->count == 0) { return(0); }
    if(ioctl(STDOUT_FILENO, TIOCGWINSZ, &window) == 0 && window.ws_col > 0) { terminal_width = window.ws_col; }
    columns = terminal_width / 2 + 1;
    if(columns > entries->count) { columns = entries->count; }
    widths = calloc(columns, sizeof(*widths));
    if(widths == NULL) { report_error(path, ENOMEM); return(1); }
    while(columns > 1) {
        memset(widths, 0, columns * sizeof(*widths));
        for(i = 0; i < entries->count; i++) {
            width = render_name(entries->names[i], 1, 0);
            column = i % columns;
            if(width > widths[column]) { widths[column] = width; }
        }
        total = 2 * (columns - 1);
        for(i = 0; i < columns; i++) { total += widths[i]; }
        if(total <= terminal_width) { break; }
        columns--;
    }
    if(columns == 1) { widths[0] = 0; }
    for(i = 0; i < entries->count; i++) {
        child = join_path(path, entries->names[i]);
        if(child == NULL) { report_error(path, ENOMEM); result = 1; break; }
        have_info = lstat(child, &info) == 0;
        if(!have_info) { report_error(child, errno); result = 1; }
        free(child);
        print_name(entries->names[i], have_info ? &info : NULL, options);
        column = i % columns;
        if(column + 1 == columns || i + 1 == entries->count) { putchar('\n'); }
        else {
            width = render_name(entries->names[i], 1, 0);
            padding = widths[column] - width + 2;
            while(padding-- > 0) { putchar(' '); }
        }
    }
    if(i < entries->count && i % columns != 0) { putchar('\n'); }
    free(widths);
    return(result);
}

size_t render_name(const char *name, int terminal, int output)
{
    const char *p = name;
    size_t length;
    size_t width = 0;
    wchar_t character;
    mbstate_t state = {0};
    int cells;

    if(!terminal) {
        if(output) { fputs(name, stdout); }
        return(strlen(name));
    }
    while(*p != '\0') {
        length = mbrtowc(&character, p, MB_CUR_MAX, &state);
        cells = length != (size_t)-1 && length != (size_t)-2 ? wcwidth(character) : -1;
        if(cells < 0) {
            if(output) { printf("\\x%02x", (unsigned char)*p); }
            width += 4;
            p++;
            memset(&state, 0, sizeof(state));
        }
        else {
            if(output) { fwrite(p, 1, length, stdout); }
            width += (size_t)cells;
            p += length;
        }
    }
    return(width);
}

int read_entries(const char *path, struct entries *entries, int all)
{
    DIR *directory;
    struct dirent *entry;
    char **names;
    char *name;
    size_t capacity;
    int error = 0;

    directory = opendir(path);
    if(directory == NULL) {
        report_error(path, errno);
        return(1);
    }
    while(1) {
        errno = 0;
        entry = readdir(directory);
        if(entry == NULL) { error = errno; break; }
        if(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) { continue; }
        if(!all && entry->d_name[0] == '.') { continue; }
        if(entries->count == entries->capacity) {
            capacity = entries->capacity == 0 ? 32 : entries->capacity * 2;
            if(capacity < entries->capacity || capacity > SIZE_MAX / sizeof(*names)) { error = ENOMEM; break; }
            names = realloc(entries->names, capacity * sizeof(*names));
            if(names == NULL) { error = ENOMEM; break; }
            entries->names = names;
            entries->capacity = capacity;
        }
        name = strdup(entry->d_name);
        if(name == NULL) { error = ENOMEM; break; }
        entries->names[entries->count++] = name;
    }
    if(closedir(directory) < 0 && error == 0) { error = errno; }
    if(error != 0) {
        report_error(path, error);
        free_entries(entries);
        return(1);
    }
    if(entries->count > 1) { qsort(entries->names, entries->count, sizeof(*entries->names), compare_names); }
    return(0);
}

void free_entries(struct entries *entries)
{
    size_t i;

    for(i = 0; i < entries->count; i++) { free(entries->names[i]); }
    free(entries->names);
}

int compare_names(const void *left, const void *right)
{
    const char *const *a = left;
    const char *const *b = right;

    return(strcmp(*a, *b));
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

char *read_link(const char *path, const struct stat *info)
{
    size_t capacity = info->st_size > 0 && (uintmax_t)info->st_size < SIZE_MAX - 1 ? (size_t)info->st_size + 1 : 128;
    char *buffer;
    ssize_t length;

    while(1) {
        buffer = malloc(capacity + 1);
        if(buffer == NULL) { return(NULL); }
        length = readlink(path, buffer, capacity);
        if(length < 0) { free(buffer); return(NULL); }
        if((size_t)length < capacity) { buffer[length] = '\0'; return(buffer); }
        free(buffer);
        if(capacity > (SIZE_MAX - 1) / 2) { errno = ENOMEM; return(NULL); }
        capacity *= 2;
    }
}

void print_name(const char *name, const struct stat *info, struct options *options)
{
    const char *color = NULL;

    if(options->color && info != NULL) {
        if(S_ISDIR(info->st_mode)) { color = "\033[1;35m"; }
        else if(S_ISLNK(info->st_mode)) { color = "\033[1;36m"; }
        else if(info->st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) { color = "\033[1;32m"; }
    }
    if(color != NULL) { fputs(color, stdout); }
    render_name(name, options->terminal, 1);
    if(color != NULL) { fputs("\033[0m", stdout); }
}

int print_entry(const char *path, const char *name, const struct stat *info, struct options *options)
{
    char timestamp[32];
    struct tm local;
    char *target;
    uintmax_t usage;
    int result = 0;

    if(options->zero) {
        fwrite(name, 1, strlen(name), stdout);
        putchar('\0');
        return(0);
    }
    if(options->disk_usage) {
        usage = 0;
        if(measure_usage(path, info, &usage, NULL) != 0) { printf("%10s ", "?"); result = 1; }
        else { printf("%10ju ", usage); }
    }
    if(options->long_format) {
        print_permissions(info->st_mode);
        if(localtime_r(&info->st_mtime, &local) == NULL || strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M", &local) == 0) {
            strcpy(timestamp, "?????????? ??:??");
        }
        printf(" %10jd %s ", (intmax_t)info->st_size, timestamp);
    }
    print_name(name, info, options);
    if(options->long_format && S_ISLNK(info->st_mode)) {
        target = read_link(path, info);
        if(target == NULL) { report_error(path, errno); result = 1; }
        else {
            fputs(" -> ", stdout);
            print_name(target, NULL, options);
            free(target);
        }
    }
    putchar('\n');
    return(result);
}

int measure_usage(const char *path, const struct stat *info, uintmax_t *total, const struct usage_ancestor *parent)
{
    struct usage_ancestor current;
    const struct usage_ancestor *ancestor;
    DIR *directory;
    struct dirent *entry;
    struct stat child_info;
    uintmax_t blocks;
    char *child;
    int error;
    int result = 0;

    if(info->st_blocks < 0 || (uintmax_t)info->st_blocks > UINTMAX_MAX / 512) {
        report_error(path, EOVERFLOW);
        return(1);
    }
    blocks = (uintmax_t)info->st_blocks * 512;
    if(*total > UINTMAX_MAX - blocks) { report_error(path, EOVERFLOW); return(1); }
    *total += blocks;
    if(!S_ISDIR(info->st_mode)) { return(0); }
    for(ancestor = parent; ancestor != NULL; ancestor = ancestor->parent) {
        if(ancestor->device == info->st_dev && ancestor->inode == info->st_ino) { report_error(path, ELOOP); return(1); }
    }
    current.device = info->st_dev;
    current.inode = info->st_ino;
    current.parent = parent;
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
        if(lstat(child, &child_info) < 0) { report_error(child, errno); result = 1; }
        else if(measure_usage(child, &child_info, total, &current) != 0) { result = 1; }
        free(child);
    }
    if(closedir(directory) < 0) { report_error(path, errno); result = 1; }
    return(result);
}

void print_permissions(mode_t mode)
{
    char text[11] = "----------";
    const mode_t bits[] = {S_IRUSR, S_IWUSR, S_IXUSR, S_IRGRP, S_IWGRP, S_IXGRP, S_IROTH, S_IWOTH, S_IXOTH};
    const char chars[] = "rwxrwxrwx";
    size_t i;

    if(S_ISDIR(mode)) { text[0] = 'd'; }
    else if(S_ISLNK(mode)) { text[0] = 'l'; }
    else if(S_ISCHR(mode)) { text[0] = 'c'; }
    else if(S_ISBLK(mode)) { text[0] = 'b'; }
    else if(S_ISFIFO(mode)) { text[0] = 'p'; }
    else if(S_ISSOCK(mode)) { text[0] = 's'; }
    for(i = 0; i < 9; i++) { if(mode & bits[i]) { text[i + 1] = chars[i]; } }
    if(mode & S_ISUID) { text[3] = mode & S_IXUSR ? 's' : 'S'; }
    if(mode & S_ISGID) { text[6] = mode & S_IXGRP ? 's' : 'S'; }
    if(mode & S_ISVTX) { text[9] = mode & S_IXOTH ? 't' : 'T'; }
    fputs(text, stdout);
}

void report_error(const char *path, int error)
{
    fprintf(stderr, "scan: %s: %s\n", path, strerror(error));
}
