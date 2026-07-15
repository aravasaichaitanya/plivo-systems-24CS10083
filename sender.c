/* Sender for a systematic erasure code.
 *
 * Each four-frame block sends the four source symbols, one XOR parity for
 * frames 0/1, one XOR parity for frames 2/3, and one independent parity over
 * all four symbols with GF(256) coefficients 1,2,4,8.  The pair parities are
 * sent as soon as their pairs are complete; the four-frame parity follows
 * frame 3.  This gives low-latency recovery for isolated loss and enough
 * independent equations to recover common bursts, while using 7 packets for
 * every 4 source frames (1.79x including the four-byte wire tag).
 *
 * Wire tag top bits:
 *   00: data sequence number
 *   01: four-frame parity, block base
 *   10: pair parity for base+0/base+1
 *   11: pair parity for base+2/base+3
 */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET socket_t;
typedef int ssize_t;
#define SOCKET_INVALID INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int socket_t;
#define SOCKET_INVALID (-1)
#endif
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SOURCE_PORT 47010
#define RELAY_PORT 47001
#define FRAME_BYTES 160
#define WIRE_BYTES (4 + FRAME_BYTES)
#define BLOCK_FRAMES 4

static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t out = 0;
    while (b != 0) {
        if (b & 1) out ^= a;
        a = (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1d : 0));
        b >>= 1;
    }
    return out;
}

static void make_four_parity(const unsigned char frames[BLOCK_FRAMES][FRAME_BYTES],
                             unsigned char out[FRAME_BYTES]) {
    static const uint8_t coeff[BLOCK_FRAMES] = {1, 2, 4, 8};
    memset(out, 0, FRAME_BYTES);
    for (int i = 0; i < BLOCK_FRAMES; ++i)
        for (int j = 0; j < FRAME_BYTES; ++j)
            out[j] ^= gf_mul(frames[i][j], coeff[i]);
}

static int send_wire(socket_t fd, const struct sockaddr_in *relay,
                     uint32_t tag, const unsigned char payload[FRAME_BYTES]) {
    unsigned char packet[WIRE_BYTES];
    uint32_t net_tag = htonl(tag);
    memcpy(packet, &net_tag, sizeof net_tag);
    memcpy(packet + sizeof net_tag, payload, FRAME_BYTES);
    return sendto(fd, (const char *)packet, sizeof packet, 0,
                  (const struct sockaddr *)relay, sizeof *relay) ==
                   (ssize_t)sizeof packet
               ? 0
               : -1;
}

int main(void) {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;
#endif
    socket_t in_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (in_fd == SOCKET_INVALID) return 1;
    struct sockaddr_in in_addr = {0};
    in_addr.sin_family = AF_INET;
    in_addr.sin_port = htons(SOURCE_PORT);
    in_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(in_fd, (struct sockaddr *)&in_addr, sizeof in_addr) < 0) {
        perror("bind source");
        return 1;
    }

    socket_t out_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (out_fd == SOCKET_INVALID) return 1;
    struct sockaddr_in relay = {0};
    relay.sin_family = AF_INET;
    relay.sin_port = htons(RELAY_PORT);
    relay.sin_addr.s_addr = inet_addr("127.0.0.1");

    unsigned char buf[WIRE_BYTES];
    unsigned char frames[BLOCK_FRAMES][FRAME_BYTES];
    unsigned int in_block = 0;
    uint32_t block_base = 0;
    for (;;) {
        ssize_t n = recvfrom(in_fd, (char *)buf, sizeof buf, 0, NULL, NULL);
        if (n < WIRE_BYTES) continue;
        uint32_t seq_net;
        memcpy(&seq_net, buf, sizeof seq_net);
        uint32_t seq = ntohl(seq_net);
        if ((seq & 0xc0000000u) != 0) continue;

        if (in_block == 0) block_base = seq;
        memcpy(frames[in_block], buf + sizeof seq_net, FRAME_BYTES);
        (void)send_wire(out_fd, &relay, seq, frames[in_block]);

        ++in_block;
        if (in_block == 2) {
            unsigned char pair[FRAME_BYTES];
            for (int j = 0; j < FRAME_BYTES; ++j)
                pair[j] = (unsigned char)(frames[0][j] ^ frames[1][j]);
            (void)send_wire(out_fd, &relay,
                            0x80000000u | (block_base & 0x3fffffffu), pair);
        } else if (in_block == BLOCK_FRAMES) {
            unsigned char pair[FRAME_BYTES], four[FRAME_BYTES];
            for (int j = 0; j < FRAME_BYTES; ++j)
                pair[j] = (unsigned char)(frames[2][j] ^ frames[3][j]);
            make_four_parity(frames, four);
            (void)send_wire(out_fd, &relay,
                            0xc0000000u | (block_base & 0x3fffffffu), pair);
            (void)send_wire(out_fd, &relay,
                            0x40000000u | (block_base & 0x3fffffffu), four);
            in_block = 0;
        }
    }
    return 0;
}
