#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

int run(const char *program, char *const args[], const char *input, const char *output);
int write_file(const char *path, const void *data, size_t length);
int file_equals(const char *path, const void *data, size_t length);
int replace_byte(const char *path, const char *needle);
void check(int condition, const char *name);

char binary_dir[PATH_MAX];
int failures = 0;

int main(void)
{
    char original[PATH_MAX], temp[] = "/tmp/neuros-check-XXXXXX";
    char *programs[] = {"beacon", "chronicle", "delta", "diffuse", "probe", "pulse", "relic", "scan", "seal", "shade", "signal", "splice", "trace", "vault"};
    char *help[] = {NULL, "--help", NULL};
    char *splice[] = {"splice", "-d", ",", "--output-delimiter", ":", "-f", "2-3,1,4-", NULL};
    char *skip[] = {"splice", "-s", "-d", ",", "-f", "1", NULL};
    char *invalid[] = {"splice", "-f", "4-2", NULL};
    char *named[] = {"splice", "-H", "-d", ",", "-f", "age,name", NULL};
    char *copy[] = {"delta", "-v", "copy", "source", "copy", NULL};
    char *compare[] = {"diffuse", "-q", "source", "copy", NULL};
    char *create_seal[] = {"seal", "source", NULL};
    char *check_seal[] = {"seal", "-c", "manifest", NULL};
    char *create_vault[] = {"vault", "create", "archive.tar", "source", NULL};
    char *verify_vault[] = {"vault", "verify", "archive.tar", NULL};
    char *unsafe_vault[] = {"vault", "create", "unsafe.tar", "../source", NULL};
    char *odd_seal[] = {"seal", "odd\nname", NULL};
    char *timeline[] = {"chronicle", "-0", "source", NULL};
    char *find[] = {"trace", "-0", "-n", "source", ".", NULL};
    char *search[] = {"signal", "-F", "hello", "source", NULL};
    char *shade[] = {"shade", "source", NULL};
    size_t i;
    const char *data = "hello\n";

    if(getcwd(original, sizeof(original)) == NULL || snprintf(binary_dir, sizeof(binary_dir), "%s/build", original) >= (int)sizeof(binary_dir) || mkdtemp(temp) == NULL || chdir(temp) != 0) { fprintf(stderr, "check: setup: %s\n", strerror(errno)); return(1); }
    for(i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        help[0] = programs[i]; check(run(programs[i], help, NULL, NULL) == 0, programs[i]);
    }
    check(write_file("input", "a,b,c,d,e\nx,y\n", 14) == 0, "field input");
    check(run("splice", splice, "input", "output") == 0 && file_equals("output", "b:c:a:d:e\ny:x\n", 14), "field ranges and output delimiter");
    check(write_file("input", "single\na,b\n", 11) == 0 && run("splice", skip, "input", "output") == 0 && file_equals("output", "a\n", 2), "only delimited");
    check(run("splice", invalid, NULL, NULL) == 2, "invalid range");
    check(write_file("input", "name,age\nA,2\n", 13) == 0 && run("splice", named, "input", "output") == 0 && file_equals("output", "age,name\n2,A\n", 13), "header selection");
    check(write_file("source", data, strlen(data)) == 0, "file fixture");
    check(run("delta", copy, NULL, NULL) == 0 && file_equals("copy", data, strlen(data)), "verified copy");
    check(run("delta", copy, NULL, NULL) == 1 && file_equals("copy", data, strlen(data)), "copy conflict");
    check(run("diffuse", compare, NULL, NULL) == 0, "equal files");
    check(run("seal", create_seal, NULL, "manifest") == 0 && run("seal", check_seal, NULL, NULL) == 0, "seal verification");
    check(run("vault", create_vault, NULL, NULL) == 0 && run("vault", verify_vault, NULL, NULL) == 0, "vault verification");
    check(run("vault", unsafe_vault, NULL, NULL) == 2 && access("unsafe.tar", F_OK) != 0, "unsafe archive path");
    check(replace_byte("archive.tar", "hello\n") == 0 && run("vault", verify_vault, NULL, NULL) == 1, "vault detects changed content");
    check(write_file("odd\nname", data, strlen(data)) == 0 && run("seal", odd_seal, NULL, "odd-manifest") == 0, "unusual manifest path");
    { char *odd_check[] = {"seal", "-c", "odd-manifest", NULL}; check(run("seal", odd_check, NULL, NULL) == 0, "verify unusual path"); }
    check(run("chronicle", timeline, NULL, "output") == 0 && file_equals("output", "source\0", 7), "timeline NUL output");
    check(run("trace", find, NULL, "output") == 0 && file_equals("output", "./source\0", 9), "trace NUL output");
    check(run("signal", search, NULL, "output") == 0 && file_equals("output", data, strlen(data)), "text search");
    check(run("shade", shade, NULL, "output") == 0 && file_equals("output", data, strlen(data)), "pager redirected output");
    check(write_file("source", "changed\n", 8) == 0, "changed fixture");
    check(run("seal", check_seal, NULL, NULL) == 1, "seal detects change");
    check(run("diffuse", compare, NULL, NULL) == 1, "diffuse detects change");
    unlink("input"); unlink("output"); unlink("source"); unlink("copy"); unlink("manifest"); unlink("archive.tar"); unlink("odd\nname"); unlink("odd-manifest");
    if(chdir(original) != 0 || rmdir(temp) != 0) { fprintf(stderr, "check: cleanup: %s\n", strerror(errno)); failures++; }
    if(failures) { fprintf(stderr, "%d check(s) failed\n", failures); return(1); }
    puts("All checks passed.");
    return(0);
}

int run(const char *program, char *const args[], const char *input, const char *output)
{
    char path[PATH_MAX];
    pid_t child;
    int in, out, error, status;

    if(snprintf(path, sizeof(path), "%s/%s", binary_dir, program) >= (int)sizeof(path)) { return(-1); }
    child = fork();
    if(child < 0) { return(-1); }
    if(child == 0) {
        in = open(input != NULL ? input : "/dev/null", O_RDONLY);
        out = open(output != NULL ? output : "/dev/null", O_WRONLY | (output != NULL ? O_CREAT | O_TRUNC : 0), 0600);
        error = open("/dev/null", O_WRONLY);
        if(in < 0 || out < 0 || error < 0 || dup2(in, 0) < 0 || dup2(out, 1) < 0 || dup2(error, 2) < 0) { _exit(127); }
        close(in); close(out); close(error); execv(path, args); _exit(127);
    }
    while(waitpid(child, &status, 0) < 0) { if(errno != EINTR) { return(-1); } }
    return(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

int write_file(const char *path, const void *data, size_t length)
{
    FILE *file = fopen(path, "wb");
    int result;

    if(file == NULL) { return(1); }
    result = fwrite(data, 1, length, file) != length;
    if(fclose(file) != 0) { result = 1; }
    return(result);
}

int file_equals(const char *path, const void *data, size_t length)
{
    FILE *file = fopen(path, "rb");
    unsigned char *buffer;
    size_t count;
    int result;

    if(file == NULL) { return(0); }
    buffer = malloc(length + 1);
    if(buffer == NULL) { fclose(file); return(0); }
    count = fread(buffer, 1, length + 1, file);
    result = count == length && !ferror(file) && memcmp(buffer, data, length) == 0;
    free(buffer); fclose(file); return(result);
}

int replace_byte(const char *path, const char *needle)
{
    FILE *file = fopen(path, "r+b");
    long length, offset;
    char *buffer, *found;
    int result = 1;

    if(file == NULL) { return(1); }
    if(fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0) { fclose(file); return(1); }
    buffer = malloc((size_t)length);
    if(buffer == NULL) { fclose(file); return(1); }
    if(fread(buffer, 1, (size_t)length, file) == (size_t)length) {
        for(offset = 0, found = NULL; offset + (long)strlen(needle) <= length; offset++) {
            if(memcmp(buffer + offset, needle, strlen(needle)) == 0) { found = buffer + offset; break; }
        }
        if(found != NULL && fseek(file, offset, SEEK_SET) == 0 && fputc('X', file) != EOF) { result = 0; }
    }
    free(buffer);
    if(fclose(file) != 0) { result = 1; }
    return(result);
}

void check(int condition, const char *name)
{
    if(!condition) { fprintf(stderr, "FAIL: %s\n", name); failures++; }
}
