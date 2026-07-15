/* Receiver for sender.c's four-frame systematic erasure code.  Media is
 * translated back to the harness format and emitted immediately when a
 * source symbol is received or reconstructed. */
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
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define MEDIA_PORT 47002
#define PLAYER_PORT 47020
#define FRAME_BYTES 160
#define WIRE_BYTES (4 + FRAME_BYTES)
#define BLOCK_FRAMES 4

typedef struct {
    unsigned char data[BLOCK_FRAMES][FRAME_BYTES];
    unsigned char pair[2][FRAME_BYTES];
    unsigned char four[FRAME_BYTES];
    unsigned char have_data;
    unsigned char have_pair;
    unsigned char have_four;
    unsigned char sent;
} Block;

static const uint8_t coeff[BLOCK_FRAMES] = {1, 2, 4, 8};

static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t out = 0;
    while (b != 0) {
        if (b & 1) out ^= a;
        a = (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1d : 0));
        b >>= 1;
    }
    return out;
}

static uint8_t gf_pow(uint8_t a, unsigned int p) {
    uint8_t out = 1;
    while (p != 0) {
        if (p & 1) out = gf_mul(out, a);
        a = gf_mul(a, a);
        p >>= 1;
    }
    return out;
}

static uint8_t gf_inv(uint8_t a) {
    return a == 0 ? 0 : gf_pow(a, 254);
}

static void xor_into(unsigned char *dst, const unsigned char *src) {
    for (int j = 0; j < FRAME_BYTES; ++j) dst[j] ^= src[j];
}

static void scaled_xor_into(unsigned char *dst, const unsigned char *src,
                            uint8_t scale) {
    for (int j = 0; j < FRAME_BYTES; ++j)
        dst[j] ^= gf_mul(src[j], scale);
}

static int missing_in_pair(const Block *b, int pair_index,
                           unsigned char missing[2]) {
    int first = pair_index * 2;
    int count = 0;
    for (int i = first; i < first + 2; ++i)
        if (!(b->have_data & (1u << i))) missing[count++] = (unsigned char)i;
    return count;
}

static void recover_one_from_pair(Block *b, int pair_index, int missing) {
    memcpy(b->data[missing], b->pair[pair_index], FRAME_BYTES);
    int first = pair_index * 2;
    for (int i = first; i < first + 2; ++i)
        if (i != missing && (b->have_data & (1u << i)))
            xor_into(b->data[missing], b->data[i]);
    b->have_data |= (unsigned char)(1u << missing);
}

static void try_recover(Block *b) {
    /* Pair parity repairs an isolated loss after only the pair's arrival. */
    for (int p = 0; p < 2; ++p) {
        unsigned char missing[2];
        if ((b->have_pair & (1u << p)) &&
            missing_in_pair(b, p, missing) == 1)
            recover_one_from_pair(b, p, missing[0]);
    }

    unsigned char missing[BLOCK_FRAMES];
    int m = 0;
    for (int i = 0; i < BLOCK_FRAMES; ++i)
        if (!(b->have_data & (1u << i))) missing[m++] = (unsigned char)i;
    if (m == 0 || !b->have_four) return;

    /* A single missing symbol can use the four-frame equation even if its
     * pair parity was lost. */
    if (m == 1) {
        unsigned char residual[FRAME_BYTES];
        memcpy(residual, b->four, FRAME_BYTES);
        for (int i = 0; i < BLOCK_FRAMES; ++i)
            if (b->have_data & (1u << i))
                scaled_xor_into(residual, b->data[i], coeff[i]);
        uint8_t inv = gf_inv(coeff[missing[0]]);
        for (int j = 0; j < FRAME_BYTES; ++j)
            b->data[missing[0]][j] = gf_mul(residual[j], inv);
        b->have_data |= (unsigned char)(1u << missing[0]);
        return;
    }

    /* Two losses in one pair are solved by that pair's XOR and the
     * independent four-frame equation. */
    if (m == 2 && (missing[0] / 2) == (missing[1] / 2) &&
        (b->have_pair & (1u << (missing[0] / 2)))) {
        unsigned char residual[FRAME_BYTES];
        memcpy(residual, b->four, FRAME_BYTES);
        for (int i = 0; i < BLOCK_FRAMES; ++i)
            if (b->have_data & (1u << i))
                scaled_xor_into(residual, b->data[i], coeff[i]);

        uint8_t a = coeff[missing[0]], c = coeff[missing[1]];
        uint8_t inv_det = gf_inv((uint8_t)(a ^ c));
        for (int j = 0; j < FRAME_BYTES; ++j) {
            unsigned char pair_residual = b->pair[missing[0] / 2][j];
            unsigned char x = (unsigned char)(gf_mul(pair_residual, c) ^
                                               residual[j]);
            x = gf_mul(x, inv_det);
            b->data[missing[0]][j] = x;
            b->data[missing[1]][j] = (unsigned char)(pair_residual ^ x);
        }
        b->have_data |= (unsigned char)((1u << missing[0]) |
                                        (1u << missing[1]));
    }
}

static void emit_new(Block *b, uint32_t base, socket_t out_fd,
                     const struct sockaddr_in *player) {
    for (int i = 0; i < BLOCK_FRAMES; ++i) {
        unsigned char bit = (unsigned char)(1u << i);
        if ((b->have_data & bit) && !(b->sent & bit)) {
            unsigned char packet[WIRE_BYTES];
            uint32_t seq_net = htonl(base + (uint32_t)i);
            memcpy(packet, &seq_net, sizeof seq_net);
            memcpy(packet + sizeof seq_net, b->data[i], FRAME_BYTES);
            (void)sendto(out_fd, (const char *)packet, sizeof packet, 0,
                         (const struct sockaddr *)player, sizeof *player);
            b->sent |= bit;
        }
    }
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
    in_addr.sin_port = htons(MEDIA_PORT);
    in_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(in_fd, (struct sockaddr *)&in_addr, sizeof in_addr) < 0) {
        perror("bind media");
        return 1;
    }

    socket_t out_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (out_fd == SOCKET_INVALID) return 1;
    struct sockaddr_in player = {0};
    player.sin_family = AF_INET;
    player.sin_port = htons(PLAYER_PORT);
    player.sin_addr.s_addr = inet_addr("127.0.0.1");

    size_t capacity = 1024;
    const char *duration = getenv("DURATION_S");
    if (duration != NULL) {
        double seconds = atof(duration);
        if (seconds > 0 && seconds < 100000)
            capacity = (size_t)(seconds * 50.0 / BLOCK_FRAMES) + 64;
    }
    Block *blocks = (Block *)calloc(capacity, sizeof *blocks);
    if (blocks == NULL) return 1;

    unsigned char buf[2048];
    for (;;) {
        ssize_t n = recvfrom(in_fd, (char *)buf, sizeof buf, 0, NULL, NULL);
        if (n < WIRE_BYTES) continue;
        uint32_t tag_net;
        memcpy(&tag_net, buf, sizeof tag_net);
        uint32_t tag = ntohl(tag_net);
        uint32_t base;
        if ((tag & 0xc0000000u) == 0)
            base = tag - (tag % BLOCK_FRAMES);
        else
            base = tag & 0x3fffffffu;
        size_t number = base / BLOCK_FRAMES;
        if (number >= capacity || base % BLOCK_FRAMES != 0) continue;
        Block *b = &blocks[number];
        if ((tag & 0xc0000000u) == 0) {
            uint32_t seq = tag;
            int index = (int)(seq - base);
            if (index < 0 || index >= BLOCK_FRAMES) continue;
            if (!(b->have_data & (1u << index))) {
                memcpy(b->data[index], buf + sizeof tag_net, FRAME_BYTES);
                b->have_data |= (unsigned char)(1u << index);
            }
        } else if ((tag & 0xc0000000u) == 0x40000000u) {
            if (!b->have_four) {
                memcpy(b->four, buf + sizeof tag_net, FRAME_BYTES);
                b->have_four = 1;
            }
        } else {
            int p = (tag & 0x40000000u) ? 1 : 0;
            if (!(b->have_pair & (1u << p))) {
                memcpy(b->pair[p], buf + sizeof tag_net, FRAME_BYTES);
                b->have_pair |= (unsigned char)(1u << p);
            }
        }
        try_recover(b);
        emit_new(b, base, out_fd, &player);
    }
    return 0;
}
