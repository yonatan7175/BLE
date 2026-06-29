/*
 * blue_nc — a tiny "netcat over BLE advertisements".
 *
 *   stdin  -> for every line shorter than 31 bytes, broadcast it as the adv
 *             payload (send_packet prepends a mod-256 checksum byte).
 *   socket -> every advertising report we receive whose checksum verifies is
 *             printed to stdout.
 *
 * One radio can't hear its own advertisements, so run this on two machines and
 * type on one to see it appear on the other.  Needs root (raw HCI socket).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include "connection_handler.h"

#define MAX_LINE     31      /* lines must be strictly shorter than this      */
#define MAX_PACKETS  16      /* most packets we parse out of one read         */

static void print_packet(const struct packet *pk)
{
    printf("[%02X:%02X:%02X:%02X:%02X:%02X] (%2u) ",
           pk->mac_addr[5], pk->mac_addr[4], pk->mac_addr[3],
           pk->mac_addr[2], pk->mac_addr[1], pk->mac_addr[0],
           pk->payload_len);

    /* readable text, with a non-printable -> '.' fallback */
    for (unsigned char j = 0; j < pk->payload_len; j++) {
        unsigned char c = pk->payload[j];
        putchar((c >= 32 && c < 127) ? c : '.');
    }
    putchar('\n');
    fflush(stdout);
}

int main(void)
{
    int sock = initiate_connection();
    if (sock < 0) {
        fprintf(stderr, "blue_nc: failed to open BLE socket (need root?)\n");
        return 1;
    }

    struct pollfd fds[2] = {
        { .fd = STDIN_FILENO, .events = POLLIN },
        { .fd = sock,         .events = POLLIN },
    };

    char          line[256];
    struct packet packets[MAX_PACKETS];

    printf("blue_nc ready — type a line (<%d bytes) + Enter to send. Ctrl+D / Ctrl+C to quit.\n",
           MAX_LINE);

    for (;;) {
        int rc = poll(fds, 2, -1);
        if (rc < 0) {
            if (errno == EINTR) break;   /* Ctrl+C (SA_RESTART is off) */
            perror("poll");
            break;
        }

        /* a dead/errored fd would otherwise make poll() spin at 100% CPU */
        if ((fds[0].revents | fds[1].revents) & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "blue_nc: socket/stdin closed or errored\n");
            break;
        }

        /* ---- outgoing: a line typed on stdin ---------------------------- */
        if (fds[0].revents & POLLIN) {
            if (fgets(line, sizeof(line), stdin) == NULL)
                break;                   /* EOF (Ctrl+D) */

            size_t len = strlen(line);
            if (len > 0 && line[len - 1] == '\n')
                line[--len] = '\0';      /* drop trailing newline */

            if (len == 0)
                continue;                /* empty line, nothing to send */
            if (len >= MAX_LINE) {
                fprintf(stderr, "blue_nc: line too long (%zu), max %d bytes\n",
                        len, MAX_LINE - 1);
                continue;
            }
            send_packet(sock, line, (unsigned char)len);
        }

        /* ---- incoming: advertising reports ------------------------------ */
        if (fds[1].revents & POLLIN) {
            size_t n = read_packets(sock, packets, MAX_PACKETS);
            for (size_t i = 0; i < n; i++)
                print_packet(&packets[i]);
        }
    }

    printf("\nblue_nc: shutting down\n");
    return 0;
}
