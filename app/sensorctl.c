/*
 * sensorctl — plain POSIX client for /dev/sensor0 (served by sensord).
 *
 * No QNX API is used here on purpose: a resource manager is supposed to
 * look like an ordinary file to its clients.
 *
 * Usage:
 *   sensorctl              one reading
 *   sensorctl --watch [n]  live readings every 500 ms (default n = 10)
 *   sensorctl --log        dump /data/sensor.log
 *
 * Build:  qcc -Vgcc_ntox86_64 -o sensorctl sensorctl.c
 */

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DEVICE_PATH "/dev/sensor0"
#define LOG_PATH     "/data/sensor.log"

static int read_once(int fd, char *buf, size_t bufsz)
{
    /* Rewind: after the previous read hit EOF the offset sits at the
     * end of the one-line reply, so seek back before reading again. */
    if (lseek(fd, 0, SEEK_SET) == -1)
        return -1;
    ssize_t n = read(fd, buf, bufsz - 1);
    if (n < 0)
        return -1;
    buf[n] = '\0';
    return 0;
}

static int cmd_watch(int n)
{
    int fd = open(DEVICE_PATH, O_RDONLY);
    if (fd == -1) {
        perror("sensorctl: open /dev/sensor0");
        return EXIT_FAILURE;
    }
    for (int i = 0; i < n; i++) {
        char buf[32];
        if (read_once(fd, buf, sizeof buf) != 0) {
            perror("sensorctl: read");
            close(fd);
            return EXIT_FAILURE;
        }
        printf("sensor: %s", buf);
        fflush(stdout);
        if (i + 1 < n)
            usleep(500000);
    }
    close(fd);
    return EXIT_SUCCESS;
}

static int cmd_log(void)
{
    FILE *f = fopen(LOG_PATH, "r");
    if (f == NULL) {
        perror("sensorctl: open /data/sensor.log");
        return EXIT_FAILURE;
    }
    char line[128];
    while (fgets(line, sizeof line, f) != NULL)
        fputs(line, stdout);
    fclose(f);
    return EXIT_SUCCESS;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "--watch") == 0) {
        int n = 10;
        if (argc >= 3)
            n = atoi(argv[2]);
        if (n <= 0)
            n = 10;
        return cmd_watch(n);
    }
    if (argc >= 2 && strcmp(argv[1], "--log") == 0)
        return cmd_log();

    /* Default: a single reading. */
    return cmd_watch(1);
}
