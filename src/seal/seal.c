#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void usage(FILE *out);
int hash_file(const char *path, unsigned char digest[32]);
int generate(int count, char **paths);
int verify(const char *manifest);
int hex_value(int c);
void print_path(FILE *out, const char *path);

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"check", required_argument, NULL, 'c'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    const char *manifest = NULL;
    int option, result;

    while((option = getopt_long(argc, argv, "c:h", options, NULL)) != -1) {
        if(option == 'h') { usage(stdout); return(fflush(stdout) == EOF ? 2 : 0); }
        if(option == 'c') { manifest = optarg; }
        else { usage(stderr); return(2); }
    }
    if((manifest != NULL && optind != argc) || (manifest == NULL && optind == argc)) { usage(stderr); return(2); }
    result = manifest != NULL ? verify(manifest) : generate(argc - optind, argv + optind);
    if(fflush(stdout) == EOF) { fprintf(stderr, "seal: output: %s\n", strerror(errno)); return(2); }
    return(result);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: seal FILE... > MANIFEST\n       seal -c MANIFEST\n");
    fprintf(out, "Create or check a NUL-delimited SHA-256 manifest.\n\n");
    fprintf(out, "  -c, --check FILE  verify a manifest (use - for standard input)\n");
    fprintf(out, "  -h, --help        show this help\n");
}

int hash_file(const char *path, unsigned char digest[32])
{
    FILE *file;
    EVP_MD_CTX *context;
    unsigned char buffer[16384];
    unsigned int length;
    size_t count;
    int error = 0, fd;
    struct stat info, after;

    fd = open(path, O_RDONLY | O_NONBLOCK);
    if(fd < 0) { return(errno ? errno : EIO); }
    if(fstat(fd, &info) != 0) { error = errno ? errno : EIO; close(fd); return(error); }
    if(!S_ISREG(info.st_mode)) { close(fd); return(EINVAL); }
    file = fdopen(fd, "rb");
    if(file == NULL) { error = errno ? errno : EIO; close(fd); return(error); }
    context = EVP_MD_CTX_new();
    if(context == NULL || EVP_DigestInit_ex(context, EVP_sha256(), NULL) != 1) { if(context != NULL) { EVP_MD_CTX_free(context); } fclose(file); return(EIO); }
    while((count = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        if(EVP_DigestUpdate(context, buffer, count) != 1) { error = EIO; break; }
    }
    if(ferror(file)) { error = errno ? errno : EIO; }
    if(!error && fstat(fd, &after) != 0) { error = errno ? errno : EIO; }
    if(!error && (info.st_dev != after.st_dev || info.st_ino != after.st_ino || info.st_size != after.st_size || info.st_mtim.tv_sec != after.st_mtim.tv_sec || info.st_mtim.tv_nsec != after.st_mtim.tv_nsec || info.st_ctim.tv_sec != after.st_ctim.tv_sec || info.st_ctim.tv_nsec != after.st_ctim.tv_nsec)) { error = EBUSY; }
    if(!error && (EVP_DigestFinal_ex(context, digest, &length) != 1 || length != 32)) { error = EIO; }
    EVP_MD_CTX_free(context);
    if(fclose(file) != 0 && !error) { error = errno ? errno : EIO; }
    return(error);
}

int generate(int count, char **paths)
{
    unsigned char digest[32];
    int i, j, error, failed = 0;

    for(i = 0; i < count; i++) {
        error = hash_file(paths[i], digest);
        if(error) { fprintf(stderr, "seal: cannot hash "); print_path(stderr, paths[i]); fprintf(stderr, ": %s\n", strerror(error)); failed = 1; continue; }
        for(j = 0; j < 32; j++) { printf("%02x", digest[j]); }
        putchar(' '); fwrite(paths[i], 1, strlen(paths[i]), stdout); putchar('\0');
    }
    return(failed ? 2 : 0);
}

int verify(const char *manifest)
{
    FILE *file;
    char *record = NULL;
    size_t capacity = 0, i;
    ssize_t length;
    unsigned char expected[32], actual[32];
    int a, b, error, invalid, changed = 0, failed = 0, records = 0;

    file = strcmp(manifest, "-") == 0 ? stdin : fopen(manifest, "rb");
    if(file == NULL) { fprintf(stderr, "seal: manifest: %s\n", strerror(errno)); return(2); }
    while((length = getdelim(&record, &capacity, '\0', file)) >= 0) {
        records++;
        if(length < 67 || record[length - 1] != '\0' || record[64] != ' ') { fprintf(stderr, "seal: malformed manifest record\n"); failed = 1; continue; }
        invalid = 0;
        for(i = 0; i < 32; i++) {
            a = hex_value((unsigned char)record[i * 2]); b = hex_value((unsigned char)record[i * 2 + 1]);
            if(a < 0 || b < 0) { invalid = 1; break; }
            expected[i] = (unsigned char)(a * 16 + b);
        }
        if(invalid) { fprintf(stderr, "seal: malformed digest\n"); failed = 1; continue; }
        error = hash_file(record + 65, actual);
        if(error) {
            printf("%s: ", error == ENOENT ? "MISSING" : "UNREADABLE"); print_path(stdout, record + 65); putchar('\n'); failed = 1;
        }
        else if(memcmp(actual, expected, 32) != 0) { fputs("CHANGED: ", stdout); print_path(stdout, record + 65); putchar('\n'); changed = 1; }
        else { fputs("OK: ", stdout); print_path(stdout, record + 65); putchar('\n'); }
    }
    if(ferror(file)) { fprintf(stderr, "seal: manifest read error\n"); failed = 1; }
    if(records == 0) { fprintf(stderr, "seal: empty manifest\n"); failed = 1; }
    free(record);
    if(file != stdin && fclose(file) != 0) { fprintf(stderr, "seal: manifest close error\n"); failed = 1; }
    return(failed ? 2 : changed ? 1 : 0);
}

int hex_value(int c)
{
    if(c >= '0' && c <= '9') { return(c - '0'); }
    if(c >= 'a' && c <= 'f') { return(c - 'a' + 10); }
    if(c >= 'A' && c <= 'F') { return(c - 'A' + 10); }
    return(-1);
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
