#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <liburing.h>

int main(void) {
    struct io_uring ring;
    io_uring_queue_init(8, &ring, 0);

    int fd = open("/dev/chardrv_lab3", O_RDWR);
    char wbuf[64] = "async write from io_uring\n";
    char rbuf[64] = {0};

    /* async write */
    struct io_uring_sqe *sqe = io_uring_get_sqe(&ring);
    io_uring_prep_write(sqe, fd, wbuf, strlen(wbuf), 0);
    io_uring_submit(&ring);
    struct io_uring_cqe *cqe;
    io_uring_wait_cqe(&ring, &cqe);
    printf("write completed: %d bytes\n", cqe->res);
    io_uring_cqe_seen(&ring, cqe);

    /* async read */
    sqe = io_uring_get_sqe(&ring);
    io_uring_prep_read(sqe, fd, rbuf, sizeof(rbuf), 0);
    io_uring_submit(&ring);
    io_uring_wait_cqe(&ring, &cqe);
    printf("read %d bytes: %s\n", cqe->res, rbuf);
    io_uring_cqe_seen(&ring, cqe);

    io_uring_queue_exit(&ring);
    close(fd);
    return 0;
}
