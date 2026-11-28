#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{

    if(argc == 2 && strcmp(argv[1], "--help") == 0) {
        printf("Usage: scan --help\n");
        printf("NeurOS file and directory inspector (under development).\n");
        return(0);
    }

    fprintf(stderr, "scan: file and directory inspection is not implemented yet\n");
    fprintf(stderr, "Try 'scan --help' for usage.\n");
    return(1);
}
