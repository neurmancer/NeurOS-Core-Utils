#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <locale.h>
#include <regex.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

struct options {
    const char *pattern;
    regex_t regex;
    size_t before;
    size_t after;
    int fixed;
    int ignore_case;
    int invert;
    int line_number;
    int follow;
    int color;
    int filename;
    int filename_mode;
};

struct line {
    char *text;
    size_t length;
    uintmax_t number;
    struct line *next;
};

struct stream {
    const char *name;
    struct options *options;
    struct line *first;
    struct line *last;
    size_t saved;
    size_t after_left;
    uintmax_t number;
    uintmax_t last_printed;
    int found;
};

void usage(FILE *out);
int parse_options(int argc, char **argv, struct options *options, int *file_index);
int parse_count(const char *text, size_t *value);
int search_file(const char *path, struct options *options, int *found);
int process_line(struct stream *stream, const char *text, size_t length);
int line_matches(struct options *options, const char *text);
const char *fixed_find(const char *text, const char *pattern, int ignore_case);
void print_line(struct stream *stream, const char *text, size_t length, uintmax_t number, int selected);
void print_text(struct options *options, const char *text, size_t length, int selected);
void print_group_start(struct stream *stream, uintmax_t number);
int save_line(struct stream *stream, const char *text, size_t length);
void clear_lines(struct stream *stream);
int append_data(char **buffer, size_t *length, size_t *capacity, const char *data, size_t count);
int process_buffer(struct stream *stream, char *buffer, size_t *length, size_t *scanned);
void report_error(const char *name, int error);

int main(int argc, char **argv)
{
    struct options options = {0};
    int index;
    int result;
    int found = 0;
    int failed = 0;
    int i;
    int error;
    char message[256];

    setlocale(LC_ALL, "");
    options.color = -1;
    result = parse_options(argc, argv, &options, &index);
    if(result != 0) {
        if(result > 0 && fflush(stdout) == EOF) { report_error("output", errno); return(2); }
        return(result < 0 ? 2 : 0);
    }
    if(!options.fixed) {
        error = regcomp(&options.regex, options.pattern, REG_EXTENDED | (options.ignore_case ? REG_ICASE : 0));
        if(error != 0) {
            regerror(error, &options.regex, message, sizeof(message));
            fprintf(stderr, "signal: invalid regular expression: %s\n", message);
            return(2);
        }
    }
    if(options.color < 0) { options.color = isatty(STDOUT_FILENO) && getenv("NO_COLOR") == NULL; }
    options.filename = options.filename_mode > 0 || (options.filename_mode == 0 && argc - index > 1);
    if(index == argc) { failed = search_file("-", &options, &found); }
    else {
        for(i = index; i < argc; i++) {
            if(search_file(argv[i], &options, &found) != 0) { failed = 1; }
        }
    }
    if(!options.fixed) { regfree(&options.regex); }
    if(fflush(stdout) == EOF) { report_error("output", errno); failed = 1; }
    if(failed) { return(2); }
    return(found ? 0 : 1);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: signal [OPTION]... PATTERN [FILE]...\n");
    fprintf(out, "Search lines using a POSIX extended regular expression. FILE defaults to stdin.\n\n");
    fprintf(out, "  -F, --fixed-strings  treat PATTERN as a literal string\n");
    fprintf(out, "  -i, --ignore-case    ignore case when matching\n");
    fprintf(out, "  -v, --invert-match   select lines that do not match\n");
    fprintf(out, "  -n, --line-number    prefix output with line numbers\n");
    fprintf(out, "  -H, --with-filename  always prefix output with the filename\n");
    fprintf(out, "  -h, --no-filename    never prefix output with the filename\n");
    fprintf(out, "  -A, --after N        show N lines after each match\n");
    fprintf(out, "  -B, --before N       show N lines before each match\n");
    fprintf(out, "  -C, --context N      show N lines before and after each match\n");
    fprintf(out, "  -f, --follow         continue reading one regular file as it grows\n");
    fprintf(out, "      --color=WHEN     highlight matches: auto, always or never\n");
    fprintf(out, "      --help           show this help\n\n");
    fprintf(out, "Follow reads existing lines first and watches the open file, not its name.\n");
    fprintf(out, "Unterminated lines in follow mode are held until a newline arrives.\n");
}

int parse_options(int argc, char **argv, struct options *options, int *file_index)
{
    static const struct option long_options[] = {
        {"fixed-strings", no_argument, NULL, 'F'},
        {"ignore-case", no_argument, NULL, 'i'},
        {"invert-match", no_argument, NULL, 'v'},
        {"line-number", no_argument, NULL, 'n'},
        {"with-filename", no_argument, NULL, 'H'},
        {"no-filename", no_argument, NULL, 'h'},
        {"after", required_argument, NULL, 'A'},
        {"before", required_argument, NULL, 'B'},
        {"context", required_argument, NULL, 'C'},
        {"follow", no_argument, NULL, 'f'},
        {"color", required_argument, NULL, 256},
        {"help", no_argument, NULL, 257},
        {NULL, 0, NULL, 0}
    };
    size_t count;
    int flag;

    opterr = 0;
    while((flag = getopt_long(argc, argv, "FivnHhA:B:C:f", long_options, NULL)) != -1) {
        if(flag == 'F') { options->fixed = 1; }
        else if(flag == 'i') { options->ignore_case = 1; }
        else if(flag == 'v') { options->invert = 1; }
        else if(flag == 'n') { options->line_number = 1; }
        else if(flag == 'H') { options->filename_mode = 1; }
        else if(flag == 'h') { options->filename_mode = -1; }
        else if(flag == 'f') { options->follow = 1; }
        else if(flag == 'A' || flag == 'B' || flag == 'C') {
            if(parse_count(optarg, &count) != 0) {
                fprintf(stderr, "signal: invalid context count: %s\n", optarg);
                return(-1);
            }
            if(flag == 'A' || flag == 'C') { options->after = count; }
            if(flag == 'B' || flag == 'C') { options->before = count; }
        }
        else if(flag == 256) {
            if(strcmp(optarg, "auto") == 0) { options->color = -1; }
            else if(strcmp(optarg, "always") == 0) { options->color = 1; }
            else if(strcmp(optarg, "never") == 0) { options->color = 0; }
            else { fprintf(stderr, "signal: invalid color mode: %s\n", optarg); return(-1); }
        }
        else if(flag == 257) { usage(stdout); return(1); }
        else { fprintf(stderr, "signal: invalid option or missing option argument\n"); return(-1); }
    }
    if(optind >= argc) { fprintf(stderr, "signal: missing pattern; try 'signal --help'\n"); return(-1); }
    options->pattern = argv[optind++];
    *file_index = optind;
    if(options->follow && (argc - optind != 1 || strcmp(argv[optind], "-") == 0)) {
        fprintf(stderr, "signal: --follow requires exactly one regular file\n");
        return(-1);
    }
    return(0);
}

int parse_count(const char *text, size_t *value)
{
    const char *p;
    char *end;
    uintmax_t number;

    if(*text == '\0') { return(-1); }
    for(p = text; *p != '\0'; p++) { if(*p < '0' || *p > '9') { return(-1); } }
    errno = 0;
    number = strtoumax(text, &end, 10);
    if(errno == ERANGE || *end != '\0' || number > SIZE_MAX) { return(-1); }
    *value = (size_t)number;
    return(0);
}

int search_file(const char *path, struct options *options, int *found)
{
    struct stream stream = {0};
    struct stat info;
    struct timespec delay = {0, 200000000};
    char block[8192];
    char *buffer = NULL;
    size_t length = 0;
    size_t capacity = 0;
    size_t scanned = 0;
    ssize_t count;
    off_t position;
    int fd;
    int result = 0;

    stream.name = strcmp(path, "-") == 0 ? "(standard input)" : path;
    stream.options = options;
    fd = strcmp(path, "-") == 0 ? STDIN_FILENO : open(path, O_RDONLY | (options->follow ? O_NONBLOCK : 0));
    if(fd < 0) { report_error(stream.name, errno); return(1); }
    if(options->follow) {
        if(fstat(fd, &info) < 0) { report_error(stream.name, errno); result = 1; goto done; }
        if(!S_ISREG(info.st_mode)) {
            fprintf(stderr, "signal: %s: --follow requires a regular file\n", stream.name);
            result = 1;
            goto done;
        }
    }
    while(1) {
        count = read(fd, block, sizeof(block));
        if(count < 0) {
            if(errno == EINTR) { continue; }
            report_error(stream.name, errno); result = 1; break;
        }
        if(count > 0) {
            if(append_data(&buffer, &length, &capacity, block, (size_t)count) != 0) {
                report_error(stream.name, ENOMEM); result = 1; break;
            }
            if(process_buffer(&stream, buffer, &length, &scanned) != 0) { result = 1; break; }
            if(fflush(stdout) == EOF) { report_error("output", errno); result = 1; break; }
        }
        else if(!options->follow) {
            if(length > 0 && process_line(&stream, buffer, length) != 0) { result = 1; }
            break;
        }
        else {
            if(fstat(fd, &info) < 0) { report_error(stream.name, errno); result = 1; break; }
            position = lseek(fd, 0, SEEK_CUR);
            if(position < 0) { report_error(stream.name, errno); result = 1; break; }
            if(info.st_size < position) {
                if(lseek(fd, 0, SEEK_SET) < 0) { report_error(stream.name, errno); result = 1; break; }
                length = 0;
                scanned = 0;
                clear_lines(&stream);
                stream.after_left = 0;
            }
            nanosleep(&delay, NULL);
        }
    }
    if(stream.found) { *found = 1; }
done:
    clear_lines(&stream);
    free(buffer);
    if(strcmp(path, "-") != 0 && close(fd) < 0) { report_error(stream.name, errno); result = 1; }
    return(result);
}

int process_line(struct stream *stream, const char *text, size_t length)
{
    struct line *line;
    int selected;

    if(memchr(text, '\0', length) != NULL) {
        fprintf(stderr, "signal: %s: NUL byte in text input\n", stream->name);
        return(1);
    }
    if(stream->number == UINTMAX_MAX) { report_error(stream->name, EOVERFLOW); return(1); }
    stream->number++;
    selected = line_matches(stream->options, text);
    if(selected < 0) { fprintf(stderr, "signal: %s: regular expression matching failed\n", stream->name); return(1); }
    if(selected) {
        stream->found = 1;
        line = stream->first;
        while(line != NULL) {
            print_group_start(stream, line->number);
            print_line(stream, line->text, line->length, line->number, 0);
            line = line->next;
        }
        clear_lines(stream);
        print_group_start(stream, stream->number);
        print_line(stream, text, length, stream->number, 1);
        stream->after_left = stream->options->after;
    }
    else if(stream->after_left > 0) {
        print_line(stream, text, length, stream->number, 0);
        stream->after_left--;
    }
    else if(stream->options->before > 0 && save_line(stream, text, length) != 0) {
        report_error(stream->name, ENOMEM);
        return(1);
    }
    return(0);
}

int line_matches(struct options *options, const char *text)
{
    int matched;
    int result;

    if(options->fixed) { matched = fixed_find(text, options->pattern, options->ignore_case) != NULL; }
    else {
        result = regexec(&options->regex, text, 0, NULL, 0);
        if(result != 0 && result != REG_NOMATCH) { return(-1); }
        matched = result == 0;
    }
    return(options->invert ? !matched : matched);
}

const char *fixed_find(const char *text, const char *pattern, int ignore_case)
{
    const unsigned char *start;
    const unsigned char *a;
    const unsigned char *b;

    for(start = (const unsigned char *)text; ; start++) {
        a = start;
        b = (const unsigned char *)pattern;
        while(*a != '\0' && *b != '\0' && (ignore_case ? tolower(*a) == tolower(*b) : *a == *b)) { a++; b++; }
        if(*b == '\0') { return((const char *)start); }
        if(*start == '\0') { return(NULL); }
    }
}

void print_group_start(struct stream *stream, uintmax_t number)
{
    if((stream->options->before > 0 || stream->options->after > 0) && stream->last_printed != 0 && number - stream->last_printed > 1) {
        puts("--");
    }
}

void print_line(struct stream *stream, const char *text, size_t length, uintmax_t number, int selected)
{
    char separator = selected ? ':' : '-';

    if(stream->options->filename) { printf("%s%c", stream->name, separator); }
    if(stream->options->line_number) { printf("%ju%c", number, separator); }
    print_text(stream->options, text, length, selected);
    if(length == 0 || text[length - 1] != '\n') { putchar('\n'); }
    stream->last_printed = number;
}

void print_text(struct options *options, const char *text, size_t length, int selected)
{
    const char *cursor = text;
    const char *match;
    size_t remaining = length;
    size_t start;
    size_t end;
    size_t advance;
    size_t pattern_length = strlen(options->pattern);
    regmatch_t found;
    mbstate_t state;

    if(!options->color || !selected || options->invert) { fwrite(text, 1, length, stdout); return; }
    while(remaining > 0) {
        if(options->fixed) {
            if(pattern_length == 0) { break; }
            match = fixed_find(cursor, options->pattern, options->ignore_case);
            if(match == NULL) { break; }
            start = (size_t)(match - cursor);
            end = start + pattern_length;
        }
        else {
            if(regexec(&options->regex, cursor, 1, &found, cursor == text ? 0 : REG_NOTBOL) != 0) { break; }
            start = (size_t)found.rm_so;
            end = (size_t)found.rm_eo;
            if(start == end) {
                if(start >= remaining) { break; }
                memset(&state, 0, sizeof(state));
                advance = mbrlen(cursor + start, remaining - start, &state);
                if(advance == (size_t)-1 || advance == (size_t)-2 || advance == 0) { advance = 1; }
                fwrite(cursor, 1, start + advance, stdout);
                cursor += start + advance;
                remaining -= start + advance;
                continue;
            }
        }
        if(end > remaining) { break; }
        fwrite(cursor, 1, start, stdout);
        fputs("\033[1;35m", stdout);
        fwrite(cursor + start, 1, end - start, stdout);
        fputs("\033[0m", stdout);
        cursor += end;
        remaining -= end;
    }
    fwrite(cursor, 1, remaining, stdout);
}

int save_line(struct stream *stream, const char *text, size_t length)
{
    struct line *line;
    struct line *old;

    line = malloc(sizeof(*line));
    if(line == NULL) { return(1); }
    line->text = malloc(length + 1);
    if(line->text == NULL) { free(line); return(1); }
    memcpy(line->text, text, length);
    line->text[length] = '\0';
    line->length = length;
    line->number = stream->number;
    line->next = NULL;
    if(stream->last != NULL) { stream->last->next = line; }
    else { stream->first = line; }
    stream->last = line;
    stream->saved++;
    if(stream->saved > stream->options->before) {
        old = stream->first;
        stream->first = old->next;
        free(old->text);
        free(old);
        stream->saved--;
    }
    return(0);
}

void clear_lines(struct stream *stream)
{
    struct line *line;
    struct line *next;

    for(line = stream->first; line != NULL; line = next) {
        next = line->next;
        free(line->text);
        free(line);
    }
    stream->first = NULL;
    stream->last = NULL;
    stream->saved = 0;
}

int append_data(char **buffer, size_t *length, size_t *capacity, const char *data, size_t count)
{
    size_t needed;
    size_t next;
    char *allocation;

    if(count > SIZE_MAX - *length - 1) { return(1); }
    needed = *length + count + 1;
    if(needed > *capacity) {
        next = *capacity == 0 ? 8192 : *capacity;
        while(next < needed) {
            if(next > SIZE_MAX / 2) { next = needed; break; }
            next *= 2;
        }
        allocation = realloc(*buffer, next);
        if(allocation == NULL) { return(1); }
        *buffer = allocation;
        *capacity = next;
    }
    memcpy(*buffer + *length, data, count);
    *length += count;
    (*buffer)[*length] = '\0';
    return(0);
}

int process_buffer(struct stream *stream, char *buffer, size_t *length, size_t *scanned)
{
    size_t start = 0;
    size_t i;
    char saved;

    for(i = *scanned; i < *length; i++) {
        if(buffer[i] == '\n') {
            saved = buffer[i];
            buffer[i] = '\0';
            if(process_line(stream, buffer + start, i - start) != 0) { return(1); }
            buffer[i] = saved;
            start = i + 1;
        }
    }
    if(start > 0) {
        memmove(buffer, buffer + start, *length - start);
        *length -= start;
        buffer[*length] = '\0';
    }
    *scanned = *length;
    return(0);
}

void report_error(const char *name, int error)
{
    fprintf(stderr, "signal: %s: %s\n", name, strerror(error));
}
