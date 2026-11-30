#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct selection {
    char **names;
    size_t *indices;
    size_t *ends;
    int *ranges;
    size_t count;
};

void usage(FILE *out);
int parse_fields(struct selection *selection, const char *text, int header);
int resolve_header(struct selection *selection, char **fields, size_t count);
int split(char *line, char delimiter, char ***fields, size_t *count);
int transform(FILE *input, struct selection *selection, char delimiter, char output_delimiter, int header, int only_delimited);
void free_selection(struct selection *selection);

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"fields", required_argument, NULL, 'f'},
        {"delimiter", required_argument, NULL, 'd'},
        {"header", no_argument, NULL, 'H'},
        {"only-delimited", no_argument, NULL, 's'},
        {"output-delimiter", required_argument, NULL, 256},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    struct selection selection = {0};
    const char *spec = NULL, *path = NULL;
    char delimiter = '\t', output_delimiter = '\t';
    int output_set = 0;
    FILE *input = stdin;
    int option, header = 0, result, only_delimited = 0;

    while((option = getopt_long(argc, argv, "f:d:Hsh", options, NULL)) != -1) {
        if(option == 'h') { usage(stdout); return(fflush(stdout) == EOF ? 1 : 0); }
        if(option == 'f') { spec = optarg; }
        else if(option == 'H') { header = 1; }
        else if(option == 's') { only_delimited = 1; }
        else if(option == 256 && strlen(optarg) == 1 && optarg[0] != '\n' && optarg[0] != '\r') { output_delimiter = optarg[0]; output_set = 1; }
        else if(option == 'd' && strlen(optarg) == 1 && optarg[0] != '\n' && optarg[0] != '\r') { delimiter = optarg[0]; }
        else { usage(stderr); return(2); }
    }
    if(spec == NULL || argc - optind > 1) { usage(stderr); return(2); }
    result = parse_fields(&selection, spec, header);
    if(result != 0) { free_selection(&selection); return(result); }
    if(optind < argc && strcmp(argv[optind], "-") != 0) {
        path = argv[optind]; input = fopen(path, "rb");
        if(input == NULL) { fprintf(stderr, "splice: cannot open input: %s\n", strerror(errno)); free_selection(&selection); return(1); }
    }
    if(!output_set) { output_delimiter = delimiter; }
    result = transform(input, &selection, delimiter, output_delimiter, header, only_delimited);
    if(input != stdin && fclose(input) != 0) { fprintf(stderr, "splice: input close: %s\n", strerror(errno)); result = 1; }
    free_selection(&selection);
    if(fflush(stdout) == EOF) { fprintf(stderr, "splice: output: %s\n", strerror(errno)); return(1); }
    return(result);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: splice -f FIELDS [-d DELIMITER] [-H] [FILE]\n");
    fprintf(out, "Select and reorder delimited fields (default delimiter: tab).\n\n");
    fprintf(out, "  -f, --fields LIST     comma-separated indices, ranges or header names\n");
    fprintf(out, "  -d, --delimiter CHAR  one-byte delimiter\n");
    fprintf(out, "  -s, --only-delimited  omit lines without the input delimiter\n");
    fprintf(out, "      --output-delimiter CHAR  set a different output delimiter\n");
    fprintf(out, "  -H, --header          select by names from the first line\n");
    fprintf(out, "  -h, --help            show this help\n");
}

int parse_fields(struct selection *selection, const char *text, int header)
{
    const char *start = text, *end;
    char *name, *tail;
    char **names;
    size_t *indices, length;
    int *ranges;
    unsigned long long value, last;
    char *dash;

    for(;;) {
        end = strchr(start, ','); length = end != NULL ? (size_t)(end - start) : strlen(start);
        if(length == 0) { fprintf(stderr, "splice: invalid field list\n"); return(2); }
        if(selection->count == SIZE_MAX / sizeof(*names)) { fprintf(stderr, "splice: out of memory\n"); return(1); }
        name = malloc(length + 1);
        if(name == NULL) { fprintf(stderr, "splice: out of memory\n"); return(1); }
        memcpy(name, start, length); name[length] = '\0';
        names = realloc(selection->names, (selection->count + 1) * sizeof(*names));
        if(names == NULL) { free(name); fprintf(stderr, "splice: out of memory\n"); return(1); }
        selection->names = names;
        indices = realloc(selection->indices, (selection->count + 1) * sizeof(*indices));
        if(indices == NULL) { free(name); fprintf(stderr, "splice: out of memory\n"); return(1); }
        selection->indices = indices;
        indices = realloc(selection->ends, (selection->count + 1) * sizeof(*indices));
        if(indices == NULL) { free(name); fprintf(stderr, "splice: out of memory\n"); return(1); }
        selection->ends = indices;
        ranges = realloc(selection->ranges, (selection->count + 1) * sizeof(*ranges));
        if(ranges == NULL) { free(name); fprintf(stderr, "splice: out of memory\n"); return(1); }
        selection->ranges = ranges;
        selection->ranges[selection->count] = 0;
        if(!header) {
            dash = strchr(name, '-');
            if(dash != NULL) { *dash = '\0'; }
            errno = 0;
            value = dash == name ? 1 : strtoull(name, &tail, 10);
            if((dash != name && (name[0] < '0' || name[0] > '9' || *tail || errno || value == 0 || value > SIZE_MAX))) {
                fprintf(stderr, "splice: invalid field range\n"); free(name); return(2);
            }
            selection->indices[selection->count] = (size_t)value - 1;
            selection->ends[selection->count] = (size_t)value - 1;
            if(dash != NULL) {
                selection->ranges[selection->count] = 1;
                if(dash[1] == '\0' && dash == name) { fprintf(stderr, "splice: invalid field range\n"); free(name); return(2); }
                if(dash[1] == '\0') { selection->ends[selection->count] = SIZE_MAX; }
                else {
                    errno = 0; last = strtoull(dash + 1, &tail, 10);
                    if(dash[1] < '0' || dash[1] > '9' || *tail || errno || last == 0 || last > SIZE_MAX || last < value) { fprintf(stderr, "splice: invalid field range\n"); free(name); return(2); }
                    selection->ends[selection->count] = (size_t)last - 1;
                }
                *dash = '-';
            }
        }
        selection->names[selection->count++] = name;
        if(end == NULL) { break; }
        start = end + 1;
    }
    return(0);
}

int resolve_header(struct selection *selection, char **fields, size_t count)
{
    size_t i, j, found;

    for(i = 0; i < selection->count; i++) {
        found = SIZE_MAX;
        for(j = 0; j < count; j++) {
            if(strcmp(selection->names[i], fields[j]) == 0) {
                if(found != SIZE_MAX) { fprintf(stderr, "splice: ambiguous header: %s\n", selection->names[i]); return(1); }
                found = j;
            }
        }
        if(found == SIZE_MAX) { fprintf(stderr, "splice: header not found: %s\n", selection->names[i]); return(1); }
        selection->indices[i] = found;
    }
    return(0);
}

int split(char *line, char delimiter, char ***fields, size_t *count)
{
    char *p;
    char **next;
    size_t n = 1, i = 0;

    for(p = line; *p; p++) { if(*p == delimiter) { n++; } }
    if(n > SIZE_MAX / sizeof(**fields)) { return(1); }
    next = malloc(n * sizeof(*next));
    if(next == NULL) { return(1); }
    next[i++] = line;
    for(p = line; *p; p++) { if(*p == delimiter) { *p = '\0'; next[i++] = p + 1; } }
    *fields = next; *count = n; return(0);
}

int transform(FILE *input, struct selection *selection, char delimiter, char output_delimiter, int header, int only_delimited)
{
    char *line = NULL, **fields;
    size_t capacity = 0, count, i, j, end;
    ssize_t length;
    int first = 1, result = 0, emitted;

    while((length = getline(&line, &capacity, input)) >= 0) {
        if(memchr(line, '\0', (size_t)length) != NULL) { fprintf(stderr, "splice: NUL byte in input\n"); result = 1; break; }
        if(length > 0 && line[length - 1] == '\n') { line[--length] = '\0'; }
        if(only_delimited && (!header || !first) && strchr(line, delimiter) == NULL) { continue; }
        if(split(line, delimiter, &fields, &count) != 0) { fprintf(stderr, "splice: out of memory\n"); result = 1; break; }
        if(header && first && resolve_header(selection, fields, count) != 0) { free(fields); result = 1; break; }
        emitted = 0;
        for(i = 0; i < selection->count; i++) {
            if(!selection->ranges[i] || header) {
                if(emitted) { putchar(output_delimiter); }
                if(selection->indices[i] < count) { fputs(fields[selection->indices[i]], stdout); }
                emitted = 1;
                continue;
            }
            end = selection->ends[i] < count ? selection->ends[i] : count - 1;
            if(selection->indices[i] >= count) { continue; }
            for(j = selection->indices[i]; j <= end; j++) {
                if(emitted) { putchar(output_delimiter); }
                fputs(fields[j], stdout); emitted = 1;
            }
        }
        putchar('\n'); free(fields); first = 0;
    }
    if(ferror(input)) { fprintf(stderr, "splice: input read error\n"); result = 1; }
    if(header && first && !result) { fprintf(stderr, "splice: input has no header\n"); result = 1; }
    free(line); return(result);
}

void free_selection(struct selection *selection)
{
    size_t i;

    for(i = 0; i < selection->count; i++) { free(selection->names[i]); }
    free(selection->names); free(selection->indices); free(selection->ends); free(selection->ranges);
}
