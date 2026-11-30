#define _POSIX_C_SOURCE 200809L

#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MANIFEST ".vault-manifest"
#define V2_HEADER "VAULT2\0"
#define V2_HEADER_SIZE 7

struct member {
    char *name;
    char *target;
    int type;
    unsigned char hash[32];
};

struct ancestor {
    dev_t device;
    ino_t inode;
    const struct ancestor *parent;
};

struct directory_metadata {
    char *name;
    mode_t mode;
    struct timespec time;
};

struct members {
    struct member *items;
    size_t count;
    size_t capacity;
};

void usage(FILE *out);
int safe_name(const char *name);
int add_member(struct members *members, const char *name, const unsigned char hash[32], int type, const char *target);
int add_link(struct archive *archive, struct members *members, int parent, const char *name, const char *archive_name, const struct stat *initial);
void free_members(struct members *members);
int create_archive(const char *path, int count, char **names);
int add_tree(struct archive *archive, struct members *members, int parent, const char *name, const char *archive_name, const struct stat *archive_info, const struct ancestor *ancestors);
char *join_name(const char *parent, const char *name);
int extract_archive(const char *path, const char *destination);
int inspect_fd(int fd, int list);
int extract_fd(int fd, int root);
int open_parent(int root, const char *name, char **leaf);
int compare_depth(const void *left, const void *right);
int inspect_archive(const char *path, int list);
int manifest_matches(const char *data, size_t length, const struct members *members, int version);
int hex_value(int c);
void print_name(FILE *out, const char *name);

int main(int argc, char **argv)
{
    int result;

    if(argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) { usage(stdout); return(fflush(stdout) == EOF ? 2 : 0); }
    if(argc < 3) { usage(stderr); return(2); }
    if(strcmp(argv[1], "create") == 0 && argc >= 4) { result = create_archive(argv[2], argc - 3, argv + 3); }
    else if(strcmp(argv[1], "list") == 0 && argc == 3) { result = inspect_archive(argv[2], 1); }
    else if(strcmp(argv[1], "verify") == 0 && argc == 3) { result = inspect_archive(argv[2], 0); }
    else if(strcmp(argv[1], "extract") == 0 && argc == 4) { result = extract_archive(argv[2], argv[3]); }
    else { usage(stderr); return(2); }
    if(fflush(stdout) == EOF) { fprintf(stderr, "vault: output: %s\n", strerror(errno)); return(2); }
    return(result);
}

void usage(FILE *out)
{
    fprintf(out, "Usage: vault create ARCHIVE FILE...\n       vault list ARCHIVE\n       vault verify ARCHIVE\n       vault extract ARCHIVE DESTINATION\n\n");
    fprintf(out, "Create, verify, list or extract an uncompressed tar archive with SHA-256 manifest.\n");
}

int safe_name(const char *name)
{
    const char *p = name, *end;
    size_t length;

    if(*p == '\0' || *p == '/' || strcmp(name, MANIFEST) == 0) { return(0); }
    while(*p) {
        end = strchr(p, '/'); length = end ? (size_t)(end - p) : strlen(p);
        if(length == 0 || (length == 1 && p[0] == '.') || (length == 2 && p[0] == '.' && p[1] == '.')) { return(0); }
        if(end == NULL) { break; }
        p = end + 1;
        if(*p == '\0') { return(0); }
    }
    return(1);
}

int add_member(struct members *members, const char *name, const unsigned char hash[32], int type, const char *target)
{
    struct member *next;
    size_t i, size;

    for(i = 0; i < members->count; i++) {
        size_t old_length = strlen(members->items[i].name), new_length = strlen(name);
        if(strcmp(members->items[i].name, name) == 0) { return(1); }
        if(old_length < new_length && name[old_length] == '/' && memcmp(members->items[i].name, name, old_length) == 0 && members->items[i].type != AE_IFDIR) { return(1); }
        if(new_length < old_length && members->items[i].name[new_length] == '/' && memcmp(name, members->items[i].name, new_length) == 0 && type != AE_IFDIR) { return(1); }
    }
    if(members->count == members->capacity) {
        size = members->capacity ? members->capacity * 2 : 32;
        if(size < members->capacity || size > SIZE_MAX / sizeof(*next)) { return(1); }
        next = realloc(members->items, size * sizeof(*next));
        if(next == NULL) { return(1); }
        members->items = next; members->capacity = size;
    }
    members->items[members->count].name = strdup(name);
    if(members->items[members->count].name == NULL) { return(1); }
    members->items[members->count].target = target != NULL ? strdup(target) : NULL;
    if(target != NULL && members->items[members->count].target == NULL) { free(members->items[members->count].name); return(1); }
    members->items[members->count].type = type;
    memcpy(members->items[members->count].hash, hash, 32);
    members->count++; return(0);
}

void free_members(struct members *members)
{
    size_t i;

    for(i = 0; i < members->count; i++) { free(members->items[i].name); free(members->items[i].target); }
    free(members->items);
}

int create_archive(const char *path, int count, char **names)
{
    struct archive *archive;
    struct archive_entry *entry;
    struct stat archive_info;
    struct members members = {0};
    char hex[68];
    size_t i, j, manifest_size = V2_HEADER_SIZE, name_length;
    int output, result = 2;

    for(i = 0; i < (size_t)count; i++) {
        if(!safe_name(names[i])) { fprintf(stderr, "vault: unsafe or reserved member name\n"); return(2); }
        for(j = 0; j < i; j++) { if(strcmp(names[i], names[j]) == 0) { fprintf(stderr, "vault: duplicate member name\n"); return(2); } }
    }
    output = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if(output < 0) { fprintf(stderr, "vault: archive: %s\n", strerror(errno)); return(2); }
    if(fstat(output, &archive_info) != 0) { fprintf(stderr, "vault: cannot inspect archive\n"); close(output); return(2); }
    archive = archive_write_new();
    if(archive == NULL) { close(output); fprintf(stderr, "vault: out of memory\n"); return(2); }
    if(archive_write_set_format_pax(archive) != ARCHIVE_OK || archive_write_set_format_option(archive, NULL, "hdrcharset", "BINARY") != ARCHIVE_OK || archive_write_open_fd(archive, output) != ARCHIVE_OK) { fprintf(stderr, "vault: cannot initialize archive\n"); goto done; }
    for(i = 0; i < (size_t)count; i++) {
        if(add_tree(archive, &members, AT_FDCWD, names[i], names[i], &archive_info, NULL) != 0) { goto done; }
    }
    for(i = 0; i < members.count; i++) {
        name_length = strlen(members.items[i].name);
        if(name_length > SIZE_MAX - 68 || manifest_size > SIZE_MAX - name_length - 68) { fprintf(stderr, "vault: manifest too large\n"); goto done; }
        manifest_size += name_length + 68;
    }
    if(manifest_size > 16777216) { fprintf(stderr, "vault: manifest exceeds 16 MiB\n"); goto done; }
    entry = archive_entry_new();
    if(entry == NULL) { goto done; }
    archive_entry_set_pathname(entry, MANIFEST); archive_entry_set_filetype(entry, AE_IFREG); archive_entry_set_perm(entry, 0600); archive_entry_set_size(entry, (la_int64_t)manifest_size);
    if(archive_write_header(archive, entry) != ARCHIVE_OK) { archive_entry_free(entry); goto done; }
    archive_entry_free(entry);
    if(archive_write_data(archive, V2_HEADER, V2_HEADER_SIZE) != V2_HEADER_SIZE) { fprintf(stderr, "vault: manifest write failed\n"); goto done; }
    for(i = 0; i < members.count; i++) {
        hex[0] = members.items[i].type == AE_IFDIR ? 'D' : members.items[i].type == AE_IFLNK ? 'L' : 'F'; hex[1] = ' ';
        for(j = 0; j < 32; j++) { snprintf(hex + 2 + j * 2, 3, "%02x", members.items[i].hash[j]); }
        hex[66] = ' ';
        if(archive_write_data(archive, hex, 67) != 67 || archive_write_data(archive, members.items[i].name, strlen(members.items[i].name) + 1) != (la_ssize_t)(strlen(members.items[i].name) + 1)) { fprintf(stderr, "vault: manifest write failed\n"); goto done; }
    }
    if(archive_write_close(archive) != ARCHIVE_OK) { fprintf(stderr, "vault: archive close failed\n"); goto done; }
    result = 0;
done:
    archive_write_free(archive);
    if(close(output) != 0) { fprintf(stderr, "vault: archive close: %s\n", strerror(errno)); result = 2; }
    free_members(&members);
    if(result != 0) { fprintf(stderr, "vault: archive may be incomplete\n"); }
    return(result);
}

char *join_name(const char *parent, const char *name)
{
    size_t a = strlen(parent), b = strlen(name);
    char *result;

    if(a > SIZE_MAX - b - 2) { return(NULL); }
    result = malloc(a + b + 2);
    if(result != NULL) { memcpy(result, parent, a); result[a] = '/'; memcpy(result + a + 1, name, b + 1); }
    return(result);
}

int add_link(struct archive *archive, struct members *members, int parent, const char *name, const char *archive_name, const struct stat *initial)
{
    struct stat after;
    struct archive_entry *entry = NULL;
    char *target = NULL;
    size_t capacity = 128;
    ssize_t length;
    unsigned char digest[32];
    unsigned int digest_length;
    int result = 1;

    for(;;) {
        if(capacity > SIZE_MAX / 2) { fprintf(stderr, "vault: link target too long\n"); goto done; }
        target = malloc(capacity + 1);
        if(target == NULL) { fprintf(stderr, "vault: out of memory\n"); goto done; }
        length = readlinkat(parent, name, target, capacity);
        if(length < 0) { fprintf(stderr, "vault: cannot read link: "); print_name(stderr, archive_name); fputc('\n', stderr); goto done; }
        if((size_t)length < capacity) { target[length] = '\0'; break; }
        free(target); target = NULL; capacity *= 2;
    }
    if(length == 0 || fstatat(parent, name, &after, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISLNK(after.st_mode) || initial->st_dev != after.st_dev || initial->st_ino != after.st_ino || initial->st_size != after.st_size || initial->st_mtim.tv_sec != after.st_mtim.tv_sec || initial->st_mtim.tv_nsec != after.st_mtim.tv_nsec || initial->st_ctim.tv_sec != after.st_ctim.tv_sec || initial->st_ctim.tv_nsec != after.st_ctim.tv_nsec) { fprintf(stderr, "vault: link changed while reading\n"); goto done; }
    if(EVP_Digest(target, (size_t)length, digest, &digest_length, EVP_sha256(), NULL) != 1 || digest_length != 32 || add_member(members, archive_name, digest, AE_IFLNK, target) != 0) { fprintf(stderr, "vault: duplicate member or link hash failed\n"); goto done; }
    entry = archive_entry_new();
    if(entry == NULL) { fprintf(stderr, "vault: out of memory\n"); goto done; }
    archive_entry_set_pathname(entry, archive_name); archive_entry_set_filetype(entry, AE_IFLNK);
    archive_entry_set_symlink(entry, target); archive_entry_set_size(entry, 0);
    archive_entry_set_perm(entry, initial->st_mode & 0777);
    archive_entry_set_mtime(entry, initial->st_mtim.tv_sec, initial->st_mtim.tv_nsec);
    if(archive_write_header(archive, entry) != ARCHIVE_OK) { fprintf(stderr, "vault: link header failed\n"); goto done; }
    result = 0;
done:
    if(entry != NULL) { archive_entry_free(entry); }
    free(target); return(result);
}

int add_tree(struct archive *archive, struct members *members, int parent, const char *name, const char *archive_name, const struct stat *archive_info, const struct ancestor *ancestors)
{
    struct stat info, after, initial;
    struct archive_entry *entry = NULL;
    struct ancestor ancestor;
    const struct ancestor *item;
    struct dirent *child;
    DIR *directory = NULL;
    EVP_MD_CTX *context = NULL;
    unsigned char digest[32];
    unsigned int digest_length;
    char buffer[65536], *child_name;
    ssize_t got;
    uintmax_t bytes = 0;
    int fd = -1, result = 1;

    if(!safe_name(archive_name)) { fprintf(stderr, "vault: unsafe or reserved member name\n"); return(1); }
    if(fstatat(parent, name, &initial, AT_SYMLINK_NOFOLLOW) != 0 || (!S_ISDIR(initial.st_mode) && !S_ISREG(initial.st_mode) && !S_ISLNK(initial.st_mode))) { fprintf(stderr, "vault: cannot archive entry: "); print_name(stderr, archive_name); fputc('\n', stderr); return(1); }
    if(S_ISLNK(initial.st_mode)) { return(add_link(archive, members, parent, name, archive_name, &initial)); }
    fd = openat(parent, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | (S_ISDIR(initial.st_mode) ? O_DIRECTORY : 0));
    if(fd < 0 || fstat(fd, &info) != 0 || info.st_dev != initial.st_dev || info.st_ino != initial.st_ino) { fprintf(stderr, "vault: cannot open source: "); print_name(stderr, archive_name); fputc('\n', stderr); goto done; }
    if(info.st_dev == archive_info->st_dev && info.st_ino == archive_info->st_ino) { fprintf(stderr, "vault: archive cannot contain itself\n"); goto done; }
    if(S_ISDIR(info.st_mode)) {
        for(item = ancestors; item != NULL; item = item->parent) { if(item->device == info.st_dev && item->inode == info.st_ino) { fprintf(stderr, "vault: directory cycle\n"); goto done; } }
    }
    entry = archive_entry_new();
    if(entry == NULL) { fprintf(stderr, "vault: out of memory\n"); goto done; }
    archive_entry_set_pathname(entry, archive_name);
    archive_entry_set_size(entry, S_ISDIR(info.st_mode) ? 0 : info.st_size);
    archive_entry_set_filetype(entry, S_ISDIR(info.st_mode) ? AE_IFDIR : AE_IFREG);
    archive_entry_set_perm(entry, info.st_mode & 0777);
    archive_entry_set_mtime(entry, info.st_mtim.tv_sec, info.st_mtim.tv_nsec);
    if(archive_write_header(archive, entry) != ARCHIVE_OK) { fprintf(stderr, "vault: archive header failed\n"); goto done; }
    archive_entry_free(entry); entry = NULL;
    context = EVP_MD_CTX_new();
    if(context == NULL || EVP_DigestInit_ex(context, EVP_sha256(), NULL) != 1) { fprintf(stderr, "vault: hash initialization failed\n"); goto done; }
    if(S_ISREG(info.st_mode)) {
        while((got = read(fd, buffer, sizeof(buffer))) != 0) {
            if(got < 0) { if(errno == EINTR) { continue; } fprintf(stderr, "vault: input read failed\n"); goto done; }
            bytes += (uintmax_t)got;
            if(EVP_DigestUpdate(context, buffer, (size_t)got) != 1 || archive_write_data(archive, buffer, (size_t)got) != got) { fprintf(stderr, "vault: archive write failed\n"); goto done; }
        }
        if(bytes != (uintmax_t)info.st_size) { fprintf(stderr, "vault: source changed while reading\n"); goto done; }
    }
    if(EVP_DigestFinal_ex(context, digest, &digest_length) != 1 || digest_length != 32 || add_member(members, archive_name, digest, S_ISDIR(info.st_mode) ? AE_IFDIR : AE_IFREG, NULL) != 0) { fprintf(stderr, "vault: duplicate member or out of memory\n"); goto done; }
    EVP_MD_CTX_free(context); context = NULL;
    if(S_ISDIR(info.st_mode)) {
        directory = fdopendir(fd);
        if(directory == NULL) { fprintf(stderr, "vault: cannot read directory\n"); goto done; }
        ancestor.device = info.st_dev; ancestor.inode = info.st_ino; ancestor.parent = ancestors;
        for(;;) {
            errno = 0; child = readdir(directory);
            if(child == NULL) { if(errno != 0) { fprintf(stderr, "vault: directory read failed\n"); goto done; } break; }
            if(strcmp(child->d_name, ".") == 0 || strcmp(child->d_name, "..") == 0) { continue; }
            child_name = join_name(archive_name, child->d_name);
            if(child_name == NULL) { fprintf(stderr, "vault: out of memory\n"); goto done; }
            if(add_tree(archive, members, fd, child->d_name, child_name, archive_info, &ancestor) != 0) { free(child_name); goto done; }
            free(child_name);
        }
    }
    if(fstat(fd, &after) != 0 || info.st_size != after.st_size || info.st_mtim.tv_sec != after.st_mtim.tv_sec || info.st_mtim.tv_nsec != after.st_mtim.tv_nsec || info.st_ctim.tv_sec != after.st_ctim.tv_sec || info.st_ctim.tv_nsec != after.st_ctim.tv_nsec) { fprintf(stderr, "vault: source changed while reading\n"); goto done; }
    result = 0;
done:
    if(entry != NULL) { archive_entry_free(entry); }
    if(context != NULL) { EVP_MD_CTX_free(context); }
    if(directory != NULL) { if(closedir(directory) != 0) { result = 1; } }
    else if(fd >= 0 && close(fd) != 0) { result = 1; }
    return(result);
}

int inspect_archive(const char *path, int list)
{
    int fd, result;

    fd = open(path, O_RDONLY | O_CLOEXEC);
    if(fd < 0) { fprintf(stderr, "vault: cannot open archive: %s\n", strerror(errno)); return(2); }
    result = inspect_fd(fd, list);
    if(close(fd) != 0 && result == 0) { fprintf(stderr, "vault: archive close failed\n"); return(2); }
    return(result);
}

int inspect_fd(int fd, int list)
{
    struct archive *archive;
    struct archive_entry *entry;
    struct members members = {0};
    EVP_MD_CTX *context = NULL;
    unsigned char digest[32];
    unsigned int digest_length;
    char buffer[65536], *manifest = NULL, *next, *clean_name = NULL;
    const char *name;
    size_t length = 0, capacity = 0, i, name_length;
    la_ssize_t got;
    int status, found = 0, result = 2;

    archive = archive_read_new();
    if(archive == NULL) { fprintf(stderr, "vault: out of memory\n"); return(2); }
    archive_read_support_filter_none(archive); archive_read_support_format_tar(archive);
    if(lseek(fd, 0, SEEK_SET) < 0 || archive_read_open_fd(archive, fd, 65536) != ARCHIVE_OK) { fprintf(stderr, "vault: cannot read archive\n"); goto done; }
    while((status = archive_read_next_header(archive, &entry)) == ARCHIVE_OK) {
        name = archive_entry_pathname(entry);
        if(name == NULL || (archive_entry_filetype(entry) != AE_IFREG && archive_entry_filetype(entry) != AE_IFDIR && archive_entry_filetype(entry) != AE_IFLNK) || archive_entry_hardlink(entry) != NULL || (archive_entry_filetype(entry) != AE_IFLNK && archive_entry_symlink(entry) != NULL) || (archive_entry_filetype(entry) == AE_IFLNK && (archive_entry_symlink(entry) == NULL || archive_entry_symlink(entry)[0] == '\0')) || (archive_entry_filetype(entry) != AE_IFREG && archive_entry_size(entry) != 0)) { fprintf(stderr, "vault: unsupported archive entry\n"); goto done; }
        if(found) { fprintf(stderr, "vault: manifest must be last\n"); goto done; }
        if(strcmp(name, MANIFEST) == 0) {
            if(archive_entry_filetype(entry) != AE_IFREG) { fprintf(stderr, "vault: invalid manifest type\n"); goto done; }
            found = 1;
            while((got = archive_read_data(archive, buffer, sizeof(buffer))) > 0) {
                if((size_t)got > 16777216 - length) { fprintf(stderr, "vault: manifest exceeds 16 MiB\n"); goto done; }
                if(length + (size_t)got > capacity) {
                    capacity = length + (size_t)got;
                    next = realloc(manifest, capacity);
                    if(next == NULL) { fprintf(stderr, "vault: out of memory\n"); goto done; }
                    manifest = next;
                }
                memcpy(manifest + length, buffer, (size_t)got); length += (size_t)got;
            }
            if(got < 0) { fprintf(stderr, "vault: manifest read failed\n"); goto done; }
            if(length >= V2_HEADER_SIZE && memcmp(manifest, V2_HEADER, V2_HEADER_SIZE) == 0) { found = 2; }
            continue;
        }
        clean_name = strdup(name);
        if(clean_name == NULL) { fprintf(stderr, "vault: out of memory\n"); goto done; }
        name_length = strlen(clean_name);
        if(archive_entry_filetype(entry) == AE_IFDIR && name_length > 0 && clean_name[name_length - 1] == '/') { clean_name[name_length - 1] = '\0'; }
        if(!safe_name(clean_name)) { fprintf(stderr, "vault: unsafe member name\n"); goto done; }
        context = EVP_MD_CTX_new();
        if(context == NULL || EVP_DigestInit_ex(context, EVP_sha256(), NULL) != 1) { fprintf(stderr, "vault: hash initialization failed\n"); goto done; }
        if(archive_entry_filetype(entry) == AE_IFLNK && EVP_DigestUpdate(context, archive_entry_symlink(entry), strlen(archive_entry_symlink(entry))) != 1) { fprintf(stderr, "vault: link hash failed\n"); goto done; }
        while((got = archive_read_data(archive, buffer, sizeof(buffer))) > 0) {
            if(EVP_DigestUpdate(context, buffer, (size_t)got) != 1) { fprintf(stderr, "vault: hash failed\n"); goto done; }
        }
        if(got < 0 || EVP_DigestFinal_ex(context, digest, &digest_length) != 1 || digest_length != 32) { fprintf(stderr, "vault: entry read failed\n"); goto done; }
        EVP_MD_CTX_free(context); context = NULL;
        if(add_member(&members, clean_name, digest, archive_entry_filetype(entry), archive_entry_filetype(entry) == AE_IFLNK ? archive_entry_symlink(entry) : NULL) != 0) { fprintf(stderr, "vault: duplicate or conflicting member, or out of memory\n"); goto done; }
        free(clean_name); clean_name = NULL;
    }
    if(status != ARCHIVE_EOF || !found || members.count == 0) { fprintf(stderr, "vault: invalid archive or missing manifest\n"); goto done; }
    result = manifest_matches(manifest, length, &members, found);
    if(result == 0) {
        if(list > 0) { for(i = 0; i < members.count; i++) { print_name(stdout, members.items[i].name); if(members.items[i].target != NULL) { fputs(" -> ", stdout); print_name(stdout, members.items[i].target); } putchar('\n'); } }
        else if(list == 0) { printf("Verified %zu member(s)\n", members.count); }
    }
    else if(result == 1) { fprintf(stderr, "vault: manifest does not match archive\n"); }
    else { fprintf(stderr, "vault: malformed manifest\n"); }
done:
    if(context != NULL) { EVP_MD_CTX_free(context); }
    free(clean_name); free(manifest); free_members(&members); archive_read_free(archive);
    return(result);
}

int extract_archive(const char *path, const char *destination)
{
    FILE *source, *snapshot;
    char buffer[65536];
    size_t length;
    int fd = -1, result = 2, verified;
    mode_t mask;

    source = fopen(path, "rb");
    if(source == NULL) { fprintf(stderr, "vault: archive: %s\n", strerror(errno)); return(2); }
    snapshot = tmpfile();
    if(snapshot == NULL) { fprintf(stderr, "vault: temporary file: %s\n", strerror(errno)); fclose(source); return(2); }
    while((length = fread(buffer, 1, sizeof(buffer), source)) > 0) {
        if(fwrite(buffer, 1, length, snapshot) != length) { fprintf(stderr, "vault: snapshot write failed\n"); goto done; }
    }
    if(ferror(source) || fflush(snapshot) != 0) { fprintf(stderr, "vault: snapshot failed\n"); goto done; }
    verified = inspect_fd(fileno(snapshot), -1);
    if(verified != 0) { result = verified; goto done; }
    mask = umask(0);
    if(mkdir(destination, 0700) != 0) { int error = errno; umask(mask); fprintf(stderr, "vault: destination: %s\n", strerror(error)); goto done; }
    umask(mask);
    fd = open(destination, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if(fd < 0) { fprintf(stderr, "vault: destination: %s\n", strerror(errno)); goto done; }
    result = extract_fd(fileno(snapshot), fd);
    if(result != 0) { fprintf(stderr, "vault: destination may contain partial extraction\n"); }
done:
    if(fd >= 0 && close(fd) != 0) { fprintf(stderr, "vault: destination close failed\n"); result = 2; }
    if(fclose(source) != 0 && result == 0) { fprintf(stderr, "vault: archive close failed\n"); result = 2; }
    if(fclose(snapshot) != 0 && result == 0) { fprintf(stderr, "vault: snapshot close failed\n"); result = 2; }
    return(result);
}

int open_parent(int root, const char *name, char **leaf)
{
    char *copy, *p, *slash;
    int fd, next, error;
    mode_t mask;

    copy = strdup(name);
    if(copy == NULL) { return(-1); }
    fd = fcntl(root, F_DUPFD_CLOEXEC, 0);
    if(fd < 0) { free(copy); return(-1); }
    p = copy;
    while((slash = strchr(p, '/')) != NULL) {
        *slash = '\0';
        mask = umask(0);
        error = mkdirat(fd, p, 0700);
        if(error != 0) { error = errno; }
        umask(mask);
        if(error != 0 && error != EEXIST) { close(fd); free(copy); errno = error; return(-1); }
        next = openat(fd, p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if(next < 0) { error = errno; close(fd); free(copy); errno = error; return(-1); }
        close(fd); fd = next; p = slash + 1;
    }
    *leaf = strdup(p);
    if(*leaf == NULL) { close(fd); free(copy); errno = ENOMEM; return(-1); }
    free(copy); return(fd);
}

int compare_depth(const void *left, const void *right)
{
    const struct directory_metadata *a = left, *b = right;
    const char *p;
    size_t da = 0, db = 0;

    for(p = a->name; *p; p++) { if(*p == '/') { da++; } }
    for(p = b->name; *p; p++) { if(*p == '/') { db++; } }
    return(da > db ? -1 : da < db ? 1 : 0);
}

int extract_fd(int fd, int root)
{
    struct archive *archive;
    struct archive_entry *entry;
    struct directory_metadata *dirs = NULL, *next;
    size_t count = 0, capacity = 0, i, length;
    char buffer[65536], *name = NULL, *leaf = NULL;
    const char *raw;
    struct timespec times[2];
    la_ssize_t got;
    ssize_t written;
    size_t offset;
    int parent = -1, output = -1, status, result = 2, error;
    mode_t mask;

    archive = archive_read_new();
    if(archive == NULL) { return(2); }
    archive_read_support_filter_none(archive); archive_read_support_format_tar(archive);
    if(lseek(fd, 0, SEEK_SET) < 0 || archive_read_open_fd(archive, fd, 65536) != ARCHIVE_OK) { fprintf(stderr, "vault: cannot reopen snapshot\n"); goto done; }
    while((status = archive_read_next_header(archive, &entry)) == ARCHIVE_OK) {
        raw = archive_entry_pathname(entry);
        if(raw == NULL) { goto done; }
        if(strcmp(raw, MANIFEST) == 0) { break; }
        name = strdup(raw);
        if(name == NULL) { goto done; }
        length = strlen(name);
        if(archive_entry_filetype(entry) == AE_IFDIR && length && name[length - 1] == '/') { name[length - 1] = '\0'; }
        if(!safe_name(name) || (archive_entry_filetype(entry) != AE_IFDIR && archive_entry_filetype(entry) != AE_IFREG && archive_entry_filetype(entry) != AE_IFLNK) || (archive_entry_filetype(entry) != AE_IFLNK && archive_entry_symlink(entry) != NULL) || (archive_entry_filetype(entry) == AE_IFLNK && (archive_entry_symlink(entry) == NULL || archive_entry_symlink(entry)[0] == '\0')) || archive_entry_hardlink(entry)) { fprintf(stderr, "vault: unsafe snapshot entry\n"); goto done; }
        parent = open_parent(root, name, &leaf);
        if(parent < 0) { fprintf(stderr, "vault: cannot create parent: %s\n", strerror(errno)); goto done; }
        if(archive_entry_filetype(entry) == AE_IFDIR) {
            mask = umask(0); error = mkdirat(parent, leaf, 0700);
            if(error != 0) { error = errno; }
            umask(mask);
            if(error != 0 && error != EEXIST) { fprintf(stderr, "vault: cannot create directory: %s\n", strerror(error)); goto done; }
            output = openat(parent, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if(output < 0) { fprintf(stderr, "vault: unsafe directory: %s\n", strerror(errno)); goto done; }
            close(output); output = -1;
            if(count == capacity) {
                size_t size = capacity ? capacity * 2 : 32;
                if(size < capacity || size > SIZE_MAX / sizeof(*dirs)) { goto done; }
                next = realloc(dirs, size * sizeof(*dirs));
                if(next == NULL) { goto done; }
                dirs = next; capacity = size;
            }
            dirs[count].name = name; name = NULL;
            dirs[count].mode = archive_entry_perm(entry) & 0777;
            dirs[count].time.tv_sec = archive_entry_mtime(entry);
            dirs[count].time.tv_nsec = archive_entry_mtime_nsec(entry); count++;
        }
        else if(archive_entry_filetype(entry) == AE_IFLNK) {
            if(symlinkat(archive_entry_symlink(entry), parent, leaf) != 0) { fprintf(stderr, "vault: cannot create symlink: %s\n", strerror(errno)); goto done; }
            times[0].tv_sec = 0; times[0].tv_nsec = UTIME_OMIT;
            times[1].tv_sec = archive_entry_mtime(entry); times[1].tv_nsec = archive_entry_mtime_nsec(entry);
            if(utimensat(parent, leaf, times, AT_SYMLINK_NOFOLLOW) != 0) { fprintf(stderr, "vault: symlink timestamp failed: %s\n", strerror(errno)); goto done; }
        }
        else {
            output = openat(parent, leaf, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
            if(output < 0) { fprintf(stderr, "vault: cannot create file: %s\n", strerror(errno)); goto done; }
            while((got = archive_read_data(archive, buffer, sizeof(buffer))) > 0) {
                offset = 0;
                while(offset < (size_t)got) {
                    written = write(output, buffer + offset, (size_t)got - offset);
                    if(written < 0 && errno == EINTR) { continue; }
                    if(written <= 0) { fprintf(stderr, "vault: extraction write failed\n"); goto done; }
                    offset += (size_t)written;
                }
            }
            if(got < 0 || fchmod(output, archive_entry_perm(entry) & 0777) != 0) { fprintf(stderr, "vault: extraction failed\n"); goto done; }
            times[0].tv_sec = 0; times[0].tv_nsec = UTIME_OMIT;
            times[1].tv_sec = archive_entry_mtime(entry); times[1].tv_nsec = archive_entry_mtime_nsec(entry);
            if(futimens(output, times) != 0) { fprintf(stderr, "vault: file metadata failed\n"); goto done; }
            if(close(output) != 0) { output = -1; fprintf(stderr, "vault: file close failed\n"); goto done; }
            output = -1;
        }
        close(parent); parent = -1; free(leaf); leaf = NULL; free(name); name = NULL;
    }
    if(status != ARCHIVE_OK || raw == NULL || strcmp(raw, MANIFEST) != 0) { fprintf(stderr, "vault: snapshot manifest missing\n"); goto done; }
    if(count > 1) { qsort(dirs, count, sizeof(*dirs), compare_depth); }
    for(i = 0; i < count; i++) {
        parent = open_parent(root, dirs[i].name, &leaf);
        if(parent < 0) { goto done; }
        output = openat(parent, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if(output < 0) { goto done; }
        times[0].tv_sec = 0; times[0].tv_nsec = UTIME_OMIT; times[1] = dirs[i].time;
        if(fchmod(output, dirs[i].mode) != 0 || futimens(output, times) != 0) { fprintf(stderr, "vault: directory metadata failed\n"); goto done; }
        if(close(output) != 0) { output = -1; goto done; }
        output = -1; close(parent); parent = -1; free(leaf); leaf = NULL;
    }
    result = 0;
done:
    if(output >= 0) { close(output); }
    if(parent >= 0) { close(parent); }
    free(name); free(leaf);
    for(i = 0; i < count; i++) { free(dirs[i].name); }
    free(dirs); archive_read_free(archive);
    return(result);
}

int manifest_matches(const char *data, size_t length, const struct members *members, int version)
{
    size_t position = version == 2 ? V2_HEADER_SIZE : 0, i, j, name_length;
    int a, b, changed = 0;
    const char *end;

    for(i = 0; i < members->count; i++) {
        if(version == 2) {
            char expected = members->items[i].type == AE_IFDIR ? 'D' : members->items[i].type == AE_IFLNK ? 'L' : 'F';
            if(length - position < 69 || data[position + 1] != ' ' || (data[position] != 'F' && data[position] != 'D' && data[position] != 'L')) { return(2); }
            if(data[position] != expected) { changed = 1; }
            position += 2;
        }
        else if(members->items[i].type == AE_IFLNK) { return(2); }
        if(length - position < 67 || data[position + 64] != ' ') { return(2); }
        for(j = 0; j < 32; j++) {
            a = hex_value((unsigned char)data[position + j * 2]); b = hex_value((unsigned char)data[position + j * 2 + 1]);
            if(a < 0 || b < 0) { return(2); }
            if((unsigned char)(a * 16 + b) != members->items[i].hash[j]) { changed = 1; }
        }
        position += 65;
        end = memchr(data + position, '\0', length - position);
        if(end == NULL || end == data + position) { return(2); }
        name_length = (size_t)(end - (data + position));
        if(strlen(members->items[i].name) != name_length || memcmp(data + position, members->items[i].name, name_length) != 0) { changed = 1; }
        position += name_length + 1;
    }
    if(position != length) { return(2); }
    return(changed ? 1 : 0);
}

int hex_value(int c)
{
    if(c >= '0' && c <= '9') { return(c - '0'); }
    if(c >= 'a' && c <= 'f') { return(c - 'a' + 10); }
    if(c >= 'A' && c <= 'F') { return(c - 'A' + 10); }
    return(-1);
}

void print_name(FILE *out, const char *name)
{
    const unsigned char *p = (const unsigned char *)name;

    while(*p) {
        if(*p < 32 || *p >= 127 || *p == '\\') { fprintf(out, "\\x%02X", *p); }
        else { fputc(*p, out); }
        p++;
    }
}
