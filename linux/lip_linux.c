#include "lip_linux.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>

#define LIP_RX_RING_CAP    16
#define LIP_ACK_TIMEOUT_MS 350
#define LIP_MAX_RETRIES    12

typedef struct {
    uint8_t len;
    uint8_t data[LIP_MAX_PAYLOAD];
} lip_rx_item_t;

static int g_sock = -1;
static struct sockaddr_in g_ine_addr;
static uint8_t g_tx_seq = 0;
static uint8_t g_last_rx_seq = 0;
static int g_has_rx = 0;

/* Kolejka kolowa buforujaca przychodzace ramki DATA podczas oczekiwania na ACK */
static lip_rx_item_t g_rx_ring[LIP_RX_RING_CAP];
static int g_rx_head = 0;
static int g_rx_tail = 0;
static int g_rx_count = 0;

static int g_has_cfg = 0;
static uint8_t g_cfg_bytes[3];

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void send_ack(uint8_t seq) {
    uint8_t buf[LIP_HDR_LEN];
    lip_hdr_t h = { LIP_TYPE_ACK, LIP_PORT_NONE, seq, 0 };
    lip_pack_hdr(buf, &h);
    sendto(g_sock, buf, LIP_HDR_LEN, 0,
           (struct sockaddr *)&g_ine_addr, sizeof(g_ine_addr));
}

static int rx_ring_push(const uint8_t *data, uint8_t len) {
    if (g_rx_count >= LIP_RX_RING_CAP) {
        return -1;
    }
    lip_rx_item_t *it = &g_rx_ring[g_rx_tail];
    it->len = len;
    if (len > 0) {
        memcpy(it->data, data, len);
    }
    g_rx_tail = (g_rx_tail + 1) % LIP_RX_RING_CAP;
    g_rx_count++;
    return 0;
}

static int rx_ring_pop(uint8_t *out_buf, uint8_t max_len) {
    if (g_rx_count <= 0) {
        return 0;
    }
    lip_rx_item_t *it = &g_rx_ring[g_rx_head];
    uint8_t n = (it->len <= max_len) ? it->len : max_len;
    if (n > 0) {
        memcpy(out_buf, it->data, n);
    }
    g_rx_head = (g_rx_head + 1) % LIP_RX_RING_CAP;
    g_rx_count--;
    return (int)n;
}

/* Przetwarza jedna przychodzaca ramke z gniazda UDP z limitem czasu SO_RCVTIMEO.
 * Jesli ramka to ACK, wpisuje jej seq do *out_ack_seq i zwraca 1. */
static int poll_one_udp(int wait_ms, int *out_ack_seq) {
    if (out_ack_seq) {
        *out_ack_seq = -1;
    }
    if (wait_ms < 1) {
        wait_ms = 1;
    }

    struct timeval tv = { .tv_sec = wait_ms / 1000, .tv_usec = (wait_ms % 1000) * 1000 };
    setsockopt(g_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    uint8_t frame[LIP_MAX_FRAME];
    ssize_t n = recvfrom(g_sock, frame, sizeof(frame), 0, NULL, NULL);
    if (n < 0) {
        return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
    }

    lip_hdr_t h;
    if (n < (ssize_t)LIP_HDR_LEN || lip_unpack_hdr(frame, &h) != 0 || n < (ssize_t)(LIP_HDR_LEN + h.len)) {
        return 0;
    }

    if (h.type == LIP_TYPE_ACK) {
        if (out_ack_seq) {
            *out_ack_seq = (int)h.seq;
        }
        return 1;
    }

    int is_dup = (g_has_rx && h.seq == g_last_rx_seq);
    if (h.type == LIP_TYPE_CONFIG && h.len >= 3) {
        if (!is_dup) {
            memcpy(g_cfg_bytes, frame + LIP_HDR_LEN, 3);
            g_has_cfg = 1;
        }
    } else if (h.type == LIP_TYPE_DATA) {
        if (!is_dup && rx_ring_push(frame + LIP_HDR_LEN, h.len) != 0) {
            return 0; /* Brak miejsca w kolejce - brak ACK wymusi retransmisje */
        }
    } else {
        return 0;
    }

    g_last_rx_seq = h.seq;
    g_has_rx = 1;
    send_ack(h.seq);
    return 0;
}

static int lip_send_reliable(uint8_t type, uint8_t port, const uint8_t *payload, uint8_t len) {
    if (g_sock < 0 || len > LIP_MAX_PAYLOAD) {
        return -1;
    }

    uint8_t frame[LIP_MAX_FRAME];
    uint8_t seq = g_tx_seq++;
    lip_hdr_t h = { type, port, seq, len };
    lip_pack_hdr(frame, &h);
    if (len > 0 && payload != NULL) {
        memcpy(frame + LIP_HDR_LEN, payload, len);
    }

    for (int attempt = 0; attempt <= LIP_MAX_RETRIES; attempt++) {
        if (sendto(g_sock, frame, (size_t)(LIP_HDR_LEN + len), 0,
                   (struct sockaddr *)&g_ine_addr, sizeof(g_ine_addr)) < 0) {
            return -1;
        }

        uint64_t deadline = now_ms() + LIP_ACK_TIMEOUT_MS;
        while (1) {
            uint64_t now = now_ms();
            if (now >= deadline) {
                break;
            }
            int ack_seq = -1;
            int r = poll_one_udp((int)(deadline - now), &ack_seq);
            if (r < 0) {
                return -1;
            }
            if (r == 1 && ack_seq == (int)seq) {
                return 0;
            }
        }
    }

    return -1;
}

int lip_init(const char *ine_ip, uint16_t ine_port, uint16_t local_port) {
    g_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_sock < 0) {
        perror("socket");
        return -1;
    }

    int opt = 1;
    setsockopt(g_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in local_addr;
    memset(&local_addr, 0, sizeof(local_addr));
    local_addr.sin_family = AF_INET;
    local_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    local_addr.sin_port = htons(local_port);

    if (bind(g_sock, (struct sockaddr *)&local_addr, sizeof(local_addr)) < 0) {
        perror("bind");
        return -1;
    }

    memset(&g_ine_addr, 0, sizeof(g_ine_addr));
    g_ine_addr.sin_family = AF_INET;
    g_ine_addr.sin_port = htons(ine_port);
    if (inet_pton(AF_INET, ine_ip, &g_ine_addr.sin_addr) != 1) {
        fprintf(stderr, "Blad: niepoprawny adres IP INE: %s\n", ine_ip);
        return -1;
    }

    g_tx_seq = 0;
    g_has_rx = 0;
    g_has_cfg = 0;
    g_rx_head = g_rx_tail = g_rx_count = 0;
    return 0;
}

int lip_register(uint8_t role, uint8_t *out_w, uint8_t *out_h, uint8_t *out_alp_addr) {
    if (lip_send_reliable(LIP_TYPE_REG, LIP_PORT_NONE, &role, 1) != 0) {
        fprintf(stderr, "Blad: brak odpowiedzi INE na rejestracje LIP_REG.\n");
        return -1;
    }

    while (!g_has_cfg) {
        if (poll_one_udp(500, NULL) < 0) {
            return -1;
        }
    }

    if (out_w)        *out_w        = g_cfg_bytes[0];
    if (out_h)        *out_h        = g_cfg_bytes[1];
    if (out_alp_addr) *out_alp_addr = g_cfg_bytes[2];
    return 0;
}

int lip_send_data(uint8_t port, const uint8_t *alp_pkt, uint8_t len) {
    return lip_send_reliable(LIP_TYPE_DATA, port, alp_pkt, len);
}

int lip_recv_data(uint8_t *out_buf, uint8_t max_len, int timeout_ms) {
    if (g_rx_count > 0) {
        return rx_ring_pop(out_buf, max_len);
    }

    uint64_t deadline = now_ms() + (uint64_t)timeout_ms;
    while (g_rx_count == 0) {
        uint64_t now = now_ms();
        if (now >= deadline) {
            return 0;
        }
        if (poll_one_udp((int)(deadline - now), NULL) < 0) {
            return -1;
        }
    }

    return rx_ring_pop(out_buf, max_len);
}
