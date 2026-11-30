#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wordexp.h>

struct paths {
    char **items;
    size_t count;
};

struct page {
    char *path;
    char *root;
};

struct options {
    const char *manpath;
    const char *pager;
    const char *section;
    const char *name;
    int local;
    int where;
    int no_pager;
};

void usage(FILE *out);
int parse_options(int argc, char **argv, struct options *options);
int valid_section(const char *section);
char *effective_manpath(void);
int parse_paths(struct paths *paths, const char *text);
void free_paths(struct paths *paths);
char *join_path(const char *left, const char *right);
char *candidate_name(const char *name, const char *section, const char *extension);
char *find_in_directory(const char *directory, const char *name, const char *section);
struct page find_page(const struct paths *paths, const char *name, const char *section);
int regular_file(const char *path);
int ends_with(const char *text, const char *suffix);
const char *decompressor(const char *path);
int resolve_alias(struct page *page);
int read_alias(const char *path, char *buffer, size_t capacity);
void run_formatter(const struct page *page, int classic, unsigned int width);
int relay_output(void);
int run_pipeline(const struct page *page, struct options *options);
void close_pipes(int pipes[][2], int count);
int wait_child(pid_t pid, int *status);
int child_ok(int status, int allow_sigpipe);
void report_error(const char *name, int error);

int main(int argc, char **argv)
{
    struct options options = {0};
    struct paths paths = {0};
    struct page page = {0};
    char *manpath = NULL;
    char *name_copy = NULL;
    char *dot;
    int result;

    result = parse_options(argc, argv, &options);
    if(result != 0) {
        if(result > 0 && fflush(stdout) == EOF) { report_error("output", errno); return(1); }
        return(result < 0 ? 2 : 0);
    }
    if(!options.local && options.section == NULL) {
        dot = strrchr(options.name, '.');
        if(dot != NULL && dot != options.name && valid_section(dot + 1)) {
            name_copy = strdup(options.name);
            if(name_copy == NULL) { report_error("memory", ENOMEM); return(1); }
            dot = strrchr(name_copy, '.');
            *dot = '\0';
            options.name = name_copy;
            options.section = dot + 1;
        }
    }
    if(options.local) {
        if(!regular_file(options.name)) { report_error(options.name, errno); free(name_copy); return(1); }
        page.path = strdup(options.name);
    }
    else {
        manpath = options.manpath != NULL ? strdup(options.manpath) : effective_manpath();
        if(manpath == NULL || parse_paths(&paths, manpath) != 0) {
            report_error("manual path", ENOMEM);
            free(manpath);
            free(name_copy);
            free_paths(&paths);
            return(1);
        }
        page = find_page(&paths, options.name, options.section);
    }
    if(page.path == NULL) {
        fprintf(stderr, "relic: no manual entry for %s", options.name);
        if(options.section != NULL) { fprintf(stderr, " in section %s", options.section); }
        fputc('\n', stderr);
        result = 1;
    }
    else if(options.where) {
        if(puts(page.path) == EOF || fflush(stdout) == EOF) { report_error("output", errno); result = 1; }
        else { result = 0; }
    }
    else if(resolve_alias(&page) != 0) { result = 1; }
    else { result = run_pipeline(&page, &options); }
    free(page.path);
    free(page.root);
    free(manpath);
    free(name_copy);
    free_paths(&paths);
    return(result);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: relic [OPTION]... [SECTION] NAME\n");
    fprintf(out, "       relic [OPTION]... NAME.SECTION\n");
    fprintf(out, "       relic -l [OPTION]... FILE\n\n");
    fprintf(out, "Read a manual page using groff and an optional terminal pager.\n\n");
    fprintf(out, "  -l, --local-file    read a manual source file directly\n");
    fprintf(out, "  -w, --where         print the source path instead of displaying it\n");
    fprintf(out, "  -M, --manpath PATH  search colon-separated manual directories\n");
    fprintf(out, "  -P, --pager COMMAND use COMMAND as the terminal pager\n");
    fprintf(out, "      --no-pager      write formatted output directly\n");
    fprintf(out, "  -h, --help          show this help\n\n");
    fprintf(out, "Pager selection: -P, MANPAGER, then shade.\n");
}

int parse_options(int argc, char **argv, struct options *options)
{
    static const struct option long_options[] = {
        {"local-file", no_argument, NULL, 'l'},
        {"where", no_argument, NULL, 'w'},
        {"manpath", required_argument, NULL, 'M'},
        {"pager", required_argument, NULL, 'P'},
        {"no-pager", no_argument, NULL, 256},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    int flag;
    int remaining;

    opterr = 0;
    while((flag = getopt_long(argc, argv, "lwM:P:h", long_options, NULL)) != -1) {
        if(flag == 'l') { options->local = 1; }
        else if(flag == 'w') { options->where = 1; }
        else if(flag == 'M') { options->manpath = optarg; }
        else if(flag == 'P') { options->pager = optarg; }
        else if(flag == 256) { options->no_pager = 1; }
        else if(flag == 'h') { usage(stdout); return(1); }
        else { fprintf(stderr, "relic: invalid option or missing argument; try --help\n"); return(-1); }
    }
    remaining = argc - optind;
    if(remaining == 1) { options->name = argv[optind]; }
    else if(remaining == 2 && !options->local && valid_section(argv[optind])) {
        options->section = argv[optind];
        options->name = argv[optind + 1];
    }
    else { fprintf(stderr, "relic: expected [SECTION] NAME, or -l FILE\n"); return(-1); }
    if(options->name[0] == '\0' || (!options->local && strchr(options->name, '/') != NULL)) {
        fprintf(stderr, "relic: invalid page name; use -l for a local file\n");
        return(-1);
    }
    return(0);
}

int valid_section(const char *section)
{
    const unsigned char *p = (const unsigned char *)section;

    if(!isdigit(*p) && *p != 'n' && *p != 'l' && *p != 'o') { return(0); }
    for(p++; *p != '\0'; p++) { if(!isalnum(*p)) { return(0); } }
    return(1);
}

char *effective_manpath(void)
{
    int pipefd[2];
    pid_t pid;
    int status;
    int nullfd;
    char block[1024];
    char *text = NULL;
    char *next;
    size_t length = 0;
    ssize_t count;
    const char *env;

    if(pipe(pipefd) == 0) {
        pid = fork();
        if(pid == 0) {
            close(pipefd[0]);
            if(dup2(pipefd[1], STDOUT_FILENO) < 0) { _exit(127); }
            close(pipefd[1]);
            nullfd = open("/dev/null", O_WRONLY);
            if(nullfd >= 0) { dup2(nullfd, STDERR_FILENO); close(nullfd); }
            execlp("manpath", "manpath", "-q", (char *)NULL);
            _exit(127);
        }
        close(pipefd[1]);
        if(pid > 0) {
            while((count = read(pipefd[0], block, sizeof(block))) != 0) {
                if(count < 0) { if(errno == EINTR) { continue; } break; }
                if((size_t)count > SIZE_MAX - length - 1) { break; }
                next = realloc(text, length + (size_t)count + 1);
                if(next == NULL) { break; }
                text = next;
                memcpy(text + length, block, (size_t)count);
                length += (size_t)count;
                text[length] = '\0';
            }
            close(pipefd[0]);
            if(wait_child(pid, &status) == 0 && child_ok(status, 0) && length > 0) {
                while(length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r')) { text[--length] = '\0'; }
                if(length > 0) { return(text); }
            }
            free(text);
        }
        else { close(pipefd[0]); }
    }
    env = getenv("MANPATH");
    if(env != NULL && *env != '\0') { return(strdup(env)); }
    return(strdup("/usr/local/man:/usr/local/share/man:/usr/share/man:/usr/man"));
}

int parse_paths(struct paths *paths, const char *text)
{
    const char *start = text;
    const char *end;
    char **items;
    char *path;
    size_t length;

    while(1) {
        end = strchr(start, ':');
        length = end != NULL ? (size_t)(end - start) : strlen(start);
        if(length > 0) {
            path = malloc(length + 1);
            if(path == NULL) { return(1); }
            memcpy(path, start, length);
            path[length] = '\0';
            if(paths->count == SIZE_MAX / sizeof(*items)) { free(path); return(1); }
            items = realloc(paths->items, (paths->count + 1) * sizeof(*items));
            if(items == NULL) { free(path); return(1); }
            paths->items = items;
            paths->items[paths->count++] = path;
        }
        if(end == NULL) { break; }
        start = end + 1;
    }
    return(0);
}

void free_paths(struct paths *paths)
{
    size_t i;

    for(i = 0; i < paths->count; i++) { free(paths->items[i]); }
    free(paths->items);
}

char *join_path(const char *left, const char *right)
{
    size_t a = strlen(left);
    size_t b = strlen(right);
    int slash = a > 0 && left[a - 1] != '/';
    char *result;

    if(a > SIZE_MAX - b - 2) { return(NULL); }
    result = malloc(a + b + (size_t)slash + 1);
    if(result == NULL) { return(NULL); }
    memcpy(result, left, a);
    if(slash) { result[a++] = '/'; }
    memcpy(result + a, right, b + 1);
    return(result);
}

char *candidate_name(const char *name, const char *section, const char *extension)
{
    size_t a = strlen(name);
    size_t b = strlen(section);
    size_t c = strlen(extension);
    char *result;

    if(a > SIZE_MAX - b - 2 || a + b + 2 > SIZE_MAX - c) { return(NULL); }
    result = malloc(a + b + c + 2);
    if(result == NULL) { return(NULL); }
    memcpy(result, name, a);
    result[a] = '.';
    memcpy(result + a + 1, section, b);
    memcpy(result + a + b + 1, extension, c + 1);
    return(result);
}

char *find_in_directory(const char *directory, const char *name, const char *section)
{
    static const char *extensions[] = {"", ".gz", ".xz", ".bz2", ".zst", NULL};
    DIR *dir;
    struct dirent *entry;
    char *file;
    char *path;
    char *best = NULL;
    size_t i;
    size_t prefix_length;
    size_t end;
    size_t j;
    int valid;

    for(i = 0; extensions[i] != NULL; i++) {
        file = candidate_name(name, section, extensions[i]);
        if(file == NULL) { return(NULL); }
        path = join_path(directory, file);
        free(file);
        if(path == NULL) { return(NULL); }
        if(regular_file(path)) { return(path); }
        free(path);
    }
    if(strlen(section) != 1) { return(NULL); }
    file = candidate_name(name, section, "");
    if(file == NULL) { return(NULL); }
    prefix_length = strlen(file);
    dir = opendir(directory);
    if(dir == NULL) { free(file); return(NULL); }
    while((entry = readdir(dir)) != NULL) {
        if(strncmp(entry->d_name, file, prefix_length) != 0) { continue; }
        end = strlen(entry->d_name);
        for(i = 1; extensions[i] != NULL; i++) {
            if(ends_with(entry->d_name, extensions[i])) { end -= strlen(extensions[i]); break; }
        }
        if(end <= prefix_length) { continue; }
        valid = 1;
        for(j = prefix_length; j < end; j++) {
            if(!isalnum((unsigned char)entry->d_name[j])) { valid = 0; break; }
        }
        if(!valid) { continue; }
        path = join_path(directory, entry->d_name);
        if(path == NULL) { break; }
        if(!regular_file(path) || (best != NULL && strcmp(path, best) >= 0)) { free(path); continue; }
        free(best);
        best = path;
    }
    closedir(dir);
    free(file);
    return(best);
}

struct page find_page(const struct paths *paths, const char *name, const char *section)
{
    static const char *sections[] = {"1", "n", "l", "8", "3", "0", "2", "3type", "5", "4", "9", "6", "7", NULL};
    struct page result = {NULL, NULL};
    char *directory_name;
    char *directory;
    const char *current;
    size_t i;
    size_t j;
    size_t length;

    for(i = 0; section != NULL ? i == 0 : sections[i] != NULL; i++) {
        current = section != NULL ? section : sections[i];
        length = strlen(current);
        directory_name = malloc(length + 4);
        if(directory_name == NULL) { return(result); }
        memcpy(directory_name, "man", 3);
        memcpy(directory_name + 3, current, length + 1);
        for(j = 0; j < paths->count; j++) {
            directory = join_path(paths->items[j], directory_name);
            if(directory == NULL) { free(directory_name); return(result); }
            result.path = find_in_directory(directory, name, current);
            free(directory);
            if(result.path != NULL) {
                result.root = strdup(paths->items[j]);
                if(result.root == NULL) { free(result.path); result.path = NULL; }
                free(directory_name);
                return(result);
            }
        }
        if(length > 1) {
            directory_name[4] = '\0';
            for(j = 0; j < paths->count; j++) {
                directory = join_path(paths->items[j], directory_name);
                if(directory == NULL) { free(directory_name); return(result); }
                result.path = find_in_directory(directory, name, current);
                free(directory);
                if(result.path != NULL) {
                    result.root = strdup(paths->items[j]);
                    if(result.root == NULL) { free(result.path); result.path = NULL; }
                    free(directory_name);
                    return(result);
                }
            }
        }
        free(directory_name);
    }
    return(result);
}

int regular_file(const char *path)
{
    struct stat info;

    if(stat(path, &info) < 0) { return(0); }
    if(!S_ISREG(info.st_mode)) { errno = EINVAL; return(0); }
    return(1);
}

int ends_with(const char *text, const char *suffix)
{
    size_t a = strlen(text);
    size_t b = strlen(suffix);

    return(a >= b && strcmp(text + a - b, suffix) == 0);
}

const char *decompressor(const char *path)
{
    if(ends_with(path, ".gz")) { return("gzip"); }
    if(ends_with(path, ".xz")) { return("xz"); }
    if(ends_with(path, ".bz2")) { return("bzip2"); }
    if(ends_with(path, ".zst")) { return("zstd"); }
    return(NULL);
}

int resolve_alias(struct page *page)
{
    static const char *extensions[] = {"", ".gz", ".xz", ".bz2", ".zst", NULL};
    char buffer[4096];
    char *target;
    char *base;
    char *candidate;
    char *expanded;
    char *slash;
    size_t i;
    size_t length;
    int depth;
    int alias;

    for(depth = 0; depth < 32; depth++) {
        alias = read_alias(page->path, buffer, sizeof(buffer));
        if(alias < 0) { return(1); }
        if(alias == 0) { return(0); }
        target = buffer + 4;
        while(*target == ' ' || *target == '\t') { target++; }
        if(*target == '/') { base = strdup(target); }
        else if(page->root != NULL) { base = join_path(page->root, target); }
        else {
            candidate = strdup(page->path);
            if(candidate == NULL) { report_error("memory", ENOMEM); return(1); }
            slash = strrchr(candidate, '/');
            if(slash != NULL) { if(slash == candidate) { slash[1] = '\0'; } else { *slash = '\0'; } }
            else { strcpy(candidate, "."); }
            base = join_path(candidate, target);
            free(candidate);
        }
        if(base == NULL) { report_error("memory", ENOMEM); return(1); }
        expanded = NULL;
        for(i = 0; extensions[i] != NULL; i++) {
            length = strlen(base);
            if(length > SIZE_MAX - strlen(extensions[i]) - 1) { break; }
            candidate = malloc(length + strlen(extensions[i]) + 1);
            if(candidate == NULL) { break; }
            strcpy(candidate, base);
            strcat(candidate, extensions[i]);
            if(regular_file(candidate)) { expanded = candidate; break; }
            free(candidate);
        }
        if(expanded == NULL) {
            fprintf(stderr, "relic: %s: cannot resolve manual alias %s\n", page->path, target);
            free(base);
            return(1);
        }
        free(base);
        free(page->path);
        page->path = expanded;
    }
    fprintf(stderr, "relic: manual alias depth limit exceeded\n");
    return(1);
}

int read_alias(const char *path, char *buffer, size_t capacity)
{
    const char *compression = decompressor(path);
    int pipefd[2];
    pid_t pid;
    size_t length = 0;
    ssize_t count;
    int status;
    char *p;
    char *end;

    if(pipe(pipefd) < 0) { report_error("pipe", errno); return(-1); }
    pid = fork();
    if(pid < 0) { report_error("fork", errno); close(pipefd[0]); close(pipefd[1]); return(-1); }
    if(pid == 0) {
        close(pipefd[0]);
        if(dup2(pipefd[1], STDOUT_FILENO) < 0) { _exit(127); }
        close(pipefd[1]);
        if(compression != NULL) { execlp(compression, compression, "-cd", "--", path, (char *)NULL); }
        else { execlp("cat", "cat", "--", path, (char *)NULL); }
        report_error(compression != NULL ? compression : "cat", errno);
        _exit(127);
    }
    close(pipefd[1]);
    while(length < capacity - 1) {
        count = read(pipefd[0], buffer + length, capacity - 1 - length);
        if(count < 0) { if(errno == EINTR) { continue; } report_error(path, errno); close(pipefd[0]); wait_child(pid, &status); return(-1); }
        if(count == 0) { break; }
        length += (size_t)count;
    }
    close(pipefd[0]);
    if(wait_child(pid, &status) != 0) { report_error("waitpid", errno); return(-1); }
    if(length == capacity - 1) { return(0); }
    if(!child_ok(status, 0)) { return(-1); }
    buffer[length] = '\0';
    if(length < 5 || memchr(buffer, '\0', length) != NULL || strncmp(buffer, ".so ", 4) != 0) { return(0); }
    p = buffer + 4;
    while(*p == ' ' || *p == '\t') { p++; }
    if(*p == '\0' || *p == '\n' || *p == '\r') { return(0); }
    end = p;
    while(*end != '\0' && *end != ' ' && *end != '\t' && *end != '\n' && *end != '\r') { end++; }
    p = end;
    while(*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') { p++; }
    if(*p != '\0') { return(0); }
    *end = '\0';
    return(1);
}

void run_formatter(const struct page *page, int classic, unsigned int width)
{
    char line_length[32];
    char title_length[32];
    char *arguments[13];
    int count = 0;

    snprintf(line_length, sizeof(line_length), "-rLL=%un", width);
    snprintf(title_length, sizeof(title_length), "-rLT=%un", width);
    arguments[count++] = "groff";
    arguments[count++] = "-Tutf8";
    if(classic) { arguments[count++] = "-P-c"; }
    arguments[count++] = "-t";
    arguments[count++] = "-e";
    arguments[count++] = "-mandoc";
    arguments[count++] = line_length;
    arguments[count++] = title_length;
    if(page->root != NULL) { arguments[count++] = "-I"; arguments[count++] = page->root; }
    arguments[count] = NULL;
    execvp(arguments[0], arguments);
}

int run_pipeline(const struct page *page, struct options *options)
{
    int pipes[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
    pid_t children[4] = {-1, -1, -1, -1};
    int statuses[4] = {0, 0, 0, 0};
    int terminal = isatty(STDOUT_FILENO);
    int use_pager = !options->no_pager && terminal;
    int plain = !terminal;
    int classic = plain || getenv("NO_COLOR") != NULL;
    struct winsize window;
    unsigned int width = 80;
    const char *pager = options->pager;
    const char *compression = decompressor(page->path);
    wordexp_t words = {0};
    int word_error;
    int stages = use_pager ? 4 : (plain ? 3 : 2);
    int i;
    int failed = 0;
    const char *stage;

    if(terminal && ioctl(STDOUT_FILENO, TIOCGWINSZ, &window) == 0 && window.ws_col > 0) { width = window.ws_col; }
    if(use_pager) {
        if(pager == NULL || *pager == '\0') { pager = getenv("MANPAGER"); }
        if(pager == NULL || *pager == '\0') { pager = "shade"; }
        word_error = wordexp(pager, &words, WRDE_NOCMD);
        if(word_error != 0 || words.we_wordc == 0) {
            if(word_error == 0 || word_error == WRDE_NOSPACE) { wordfree(&words); }
            fprintf(stderr, "relic: invalid pager command\n");
            return(1);
        }
    }
    for(i = 0; i < stages - 1; i++) {
        if(pipe(pipes[i]) < 0) {
            report_error("pipe", errno);
            close_pipes(pipes, 3);
            if(use_pager) { wordfree(&words); }
            return(1);
        }
    }
    for(i = 0; i < stages; i++) {
        children[i] = fork();
        if(children[i] < 0) { report_error("fork", errno); failed = 1; break; }
        if(children[i] == 0) {
            if(i > 0 && dup2(pipes[i - 1][0], STDIN_FILENO) < 0) { report_error("dup2", errno); _exit(127); }
            if(i < stages - 1 && dup2(pipes[i][1], STDOUT_FILENO) < 0) { report_error("dup2", errno); _exit(127); }
            close_pipes(pipes, 3);
            if(i == 0) {
                if(compression != NULL) { execlp(compression, compression, "-cd", "--", page->path, (char *)NULL); }
                else { execlp("cat", "cat", "--", page->path, (char *)NULL); }
                report_error(compression != NULL ? compression : "cat", errno);
            }
            else if(i == 1) {
                run_formatter(page, classic, width);
                report_error("groff", errno);
            }
            else if(plain) { execlp("col", "col", "-b", (char *)NULL); report_error("col", errno); }
            else if(i == 2) { _exit(relay_output()); }
            else {
                execvp(words.we_wordv[0], words.we_wordv);
                report_error(words.we_wordv[0], errno);
            }
            _exit(127);
        }
    }
    close_pipes(pipes, 3);
    if(failed) { for(i = 0; i < stages; i++) { if(children[i] > 0) { kill(children[i], SIGTERM); } } }
    for(i = 0; i < stages; i++) {
        if(children[i] > 0 && wait_child(children[i], &statuses[i]) != 0) { report_error("waitpid", errno); failed = 1; }
    }
    if(!failed) {
        for(i = 0; i < stages; i++) {
            if(!child_ok(statuses[i], use_pager && i < stages - 1 && child_ok(statuses[stages - 1], 0))) {
                if(i == 0) { stage = compression != NULL ? compression : "cat"; }
                else if(i == 1) { stage = "groff"; }
                else if(plain) { stage = "col"; }
                else if(i == 2) { stage = "pager relay"; }
                else { stage = "pager"; }
                if(WIFEXITED(statuses[i])) { fprintf(stderr, "relic: %s exited with status %d\n", stage, WEXITSTATUS(statuses[i])); }
                else if(WIFSIGNALED(statuses[i])) { fprintf(stderr, "relic: %s terminated by signal %d\n", stage, WTERMSIG(statuses[i])); }
                failed = 1;
            }
        }
    }
    if(use_pager) { wordfree(&words); }
    return(failed ? 1 : 0);
}

int relay_output(void)
{
    char buffer[8192];
    ssize_t count;
    ssize_t written;
    size_t offset;
    int closed = 0;

    if(signal(SIGPIPE, SIG_IGN) == SIG_ERR) { report_error("signal", errno); return(1); }
    while(1) {
        count = read(STDIN_FILENO, buffer, sizeof(buffer));
        if(count < 0) { if(errno == EINTR) { continue; } report_error("pager input", errno); return(1); }
        if(count == 0) { return(0); }
        if(closed) { continue; }
        offset = 0;
        while(offset < (size_t)count) {
            written = write(STDOUT_FILENO, buffer + offset, (size_t)count - offset);
            if(written < 0) {
                if(errno == EINTR) { continue; }
                if(errno == EPIPE) { closed = 1; break; }
                report_error("pager output", errno);
                return(1);
            }
            offset += (size_t)written;
        }
    }
}

void close_pipes(int pipes[][2], int count)
{
    int i;

    for(i = 0; i < count; i++) {
        if(pipes[i][0] >= 0) { close(pipes[i][0]); }
        if(pipes[i][1] >= 0) { close(pipes[i][1]); }
    }
}

int wait_child(pid_t pid, int *status)
{
    while(waitpid(pid, status, 0) < 0) { if(errno != EINTR) { return(1); } }
    return(0);
}

int child_ok(int status, int allow_sigpipe)
{
    if(WIFEXITED(status) && WEXITSTATUS(status) == 0) { return(1); }
    if(allow_sigpipe && WIFSIGNALED(status) && WTERMSIG(status) == SIGPIPE) { return(1); }
    return(0);
}

void report_error(const char *name, int error)
{
    fprintf(stderr, "relic: %s: %s\n", name, strerror(error));
}
