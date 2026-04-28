#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

int main(void) {
    int fd = open("/dev/chardrv_lab3", O_RDWR);
    char *p = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    printf("mmap content: %s\n", p);
    strcpy(p, "Modified from userspace!\n");
    munmap(p, 4096);
    close(fd);
    return 0;
}
