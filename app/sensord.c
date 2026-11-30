/*
 * sensord — QNX 8.0 resource manager demo.
 *
 * Exposes a simulated temperature sensor as a POSIX device, /dev/sensor0.
 * Any client can open() / read() it with plain POSIX calls — the QNX
 * message-passing machinery underneath is invisible to the client, which
 * is exactly the point of a resource manager.
 *
 * QNX-specific pieces demonstrated:
 *   - resmgr_attach()  : register a pathname in the filesystem namespace
 *   - dispatch loop    : dispatch_block() / dispatch_handler()
 *   - pulses + timers  : 100 ms timer pulse drives the sensor simulation
 *
 * Build:  qcc -Vgcc_ntox86_64 -o sensord sensord.c
 * Run:    /data/sensord &        (in the QNX guest)
 * Read:   cat /dev/sensor0      or  sensorctl --watch
 */

#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* <sys/iofunc.h> MUST come before <sys/dispatch.h>/<sys/resmgr.h>: it
 * defines RESMGR_OCB_T as struct _iofunc_ocb (which carries the .offset
 * field io_read() needs); dispatch.h pulls in resmgr.h, whose #ifndef
 * guard then keeps that definition instead of defaulting to void. */
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <time.h>
#include <unistd.h>

#define DEVICE_PATH     "/dev/sensor0"
#define LOG_PATH         "/data/sensor.log"
#define PULSE_CODE       (_PULSE_CODE_MINAVAIL + 1)
#define SAMPLE_MS        100          /* sensor update interval */
#define LOG_EVERY_N      10           /* log one line per second */

static double g_temp_c = 24.5;       /* latest simulated reading */
static time_t g_start_time;          /* for the sine drift */

/* Recompute the simulated temperature: 24.5 C base, +/-3 C slow sine
 * drift over a 60 s period, plus small random noise. */
static double sample_temperature(void)
{
    double elapsed = (double)(time(NULL) - g_start_time);
    double drift = 3.0 * sin(elapsed * 2.0 * M_PI / 60.0);
    double noise = ((double)rand() / (double)RAND_MAX - 0.5) * 0.4;
    return 24.5 + drift + noise;
}

static void log_reading(void)
{
    FILE *f = fopen(LOG_PATH, "a");
    if (f == NULL)
        return;
    char tbuf[32];
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(tbuf, sizeof tbuf, "%Y-%m-%d %H:%M:%S", &tmv);
    fprintf(f, "%s  %.2f C\n", tbuf, g_temp_c);
    fclose(f);
}

/* Pulse handler: the 100 ms timer fires this. Runs in the dispatch thread,
 * so no locking is needed against io_read(). */
static int pulse_handler(message_context_t *ctp, int code, unsigned flags,
                         void *handle)
{
    static int count = 0;
    (void)ctp; (void)code; (void)flags; (void)handle;
    g_temp_c = sample_temperature();
    if (++count % LOG_EVERY_N == 0)
        log_reading();
    return 0;
}

/* read() on /dev/sensor0 returns one line: "26.31 C\n". */
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    char buf[32];
    int len = snprintf(buf, sizeof buf, "%.2f C\n", g_temp_c);
    if (len < 0)
        return errno;

    /* Canonical first step (per sys/iofunc.h: "Should be at start of
     * read handler function"). Verifies the request; for a character
     * device it does not apply the regular-file EOF size check. */
    int nonblock;
    int status = iofunc_read_verify(ctp, msg, ocb, &nonblock);
    if (status != EOK)
        return status;

    /* EOF once the client has consumed the whole line. The MsgReply
     * STATUS is what read() returns, so EOF = status 0. */
    if (ocb->offset >= len) {
        MsgReply(ctp->rcvid, 0, NULL, 0);
        return _RESMGR_NOREPLY;
    }
    int nbytes = msg->i.nbytes;
    if (nbytes > len - (int)ocb->offset)
        nbytes = len - (int)ocb->offset;
    /* NOTE: the MsgReply STATUS is the byte count read() returns — NOT
     * EOK. Passing EOK (0) here made every read return 0 bytes even
     * though 8 bytes of data were copied (QNX docs sample io_read1.c). */
    if (MsgReply(ctp->rcvid, nbytes, buf + ocb->offset, nbytes) == -1)
        return errno;
    ocb->offset += nbytes;
    return _RESMGR_NOREPLY;
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    dispatch_t *dpp;
    resmgr_attr_t resmgr_attr;
    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t io_funcs;
    iofunc_attr_t attr;
    dispatch_context_t *ctp;
    int id;

    srand((unsigned)time(NULL));
    g_start_time = time(NULL);
    g_temp_c = sample_temperature();

    /* 1. Create the dispatch channel. */
    dpp = dispatch_create();
    if (dpp == NULL) {
        fprintf(stderr, "sensord: dispatch_create failed: %s\n",
                strerror(errno));
        return EXIT_FAILURE;
    }

    /* 2. Set up the connect/io function tables. Defaults everywhere
     * except read(), which is the whole point of this device. */
    memset(&resmgr_attr, 0, sizeof resmgr_attr);
    resmgr_attr.nparts_max = 1;
    resmgr_attr.msg_max_size = 2048;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;

    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

    /* 3. Register /dev/sensor0 in the pathname space. */
    id = resmgr_attach(dpp, &resmgr_attr, DEVICE_PATH, _FTYPE_ANY, 0,
                       &connect_funcs, &io_funcs, &attr);
    if (id == -1) {
        fprintf(stderr, "sensord: resmgr_attach %s failed: %s\n",
                DEVICE_PATH, strerror(errno));
        return EXIT_FAILURE;
    }

    /* 4. Timer pulse: 100 ms, repeating, delivered to our own channel. */
    if (pulse_attach(dpp, 0, PULSE_CODE, pulse_handler, NULL) == -1) {
        fprintf(stderr, "sensord: pulse_attach failed: %s\n",
                strerror(errno));
        return EXIT_FAILURE;
    }
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (coid == -1) {
        fprintf(stderr, "sensord: message_connect failed: %s\n",
                strerror(errno));
        return EXIT_FAILURE;
    }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_CODE, 0);
    timer_t timerid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &timerid) == -1) {
        fprintf(stderr, "sensord: timer_create failed: %s\n",
                strerror(errno));
        return EXIT_FAILURE;
    }
    struct itimerspec ts;
    ts.it_value.tv_sec = 0;
    ts.it_value.tv_nsec = SAMPLE_MS * 1000000L;
    ts.it_interval = ts.it_value;
    if (timer_settime(timerid, 0, &ts, NULL) == -1) {
        fprintf(stderr, "sensord: timer_settime failed: %s\n",
                strerror(errno));
        return EXIT_FAILURE;
    }

    fprintf(stderr, "sensord: /dev/sensor0 registered, sampling every %d ms\n",
            SAMPLE_MS);
    fflush(stderr);

    /* 5. The dispatch loop: block for a message, handle it, repeat. */
    ctp = dispatch_context_alloc(dpp);
    for (;;) {
        ctp = dispatch_block(ctp);
        if (ctp == NULL) {
            fprintf(stderr, "sensord: dispatch_block failed: %s\n",
                    strerror(errno));
            return EXIT_FAILURE;
        }
        dispatch_handler(ctp);
    }
}
