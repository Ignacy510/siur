#include "lip_linux.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define LIP_RX_RING_CAP   16
#define LIP_ACK_TIMEOUT_MS 350
#define LIP_MAX_RETRIES   12

typedef struct {
    uint8_t port;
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

/* Zapis ostatnio odebranej ramki CONFIG (na wypadek opoznionej obslugi) */
static int g_has_cfg = 0;
static uint8_t g_cfg_bytes[3];

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void send_ack(uint8_t seq) {
    uint8_t buf[LIP_HDR_LEN];
    lip_hdr_t h = {
        .ver = LIP_VERSION,
        .type = LIP_TYPE_ACK,
        .flags = 0,
        .port = LIP_PORT_NONE,
        .seq = seq,
        .len = 0
    };
    lip_pack_hdr(buf, &h);
    sendto(g_sock, buf, LIP_HDR_LEN, 0,
           (struct sockaddr *)&g_ine_addr, sizeof(g_ine_addr));
}

static int rx_ring_push(uint8_t port, const uint8_t *data, uint8_t len) {
    if (g_rx_count >= LIP_RX_RING_CAP) {
        return -1;
    }
    lip_rx_item_t *it = &g_rx_ring[g_rx_tail];
    it->port = port;
    it->len = len;
    if (len > 0) {
        memcpy(it->data, data, len);
    }
    g_rx_tail = (g_rx_tail + 1) % LIP_RX_RING_CAP;
    g_rx_count++;
    return 0;
}

static int rx_ring_pop(uint8_t *out_port, uint8_t *out_buf, uint8_t max_len) {
    if (g_rx_count <= 0) {
        return 0;
    }
    lip_rx_item_t *it = &g_rx_ring[g_rx_head];
    uint8_t n = (it->len <= max_len) ? it->len : max_len;
    if (out_port) {
        *out_port = it->port;
    }
    if (n > 0) {
        memcpy(out_buf, it->data, n);
    }
    g_rx_head = (g_rx_head + 1) % LIP_RX_RING_CAP;
    g_rx_count--;
    return (int)n;
}

/* Przetwarza jedna przychodzaca ramke z gniazda UDP.
 * Jesli ramka to ACK, wpisuje jej seq do *out_ack_seq i zwraca 1.
 * Zwraca 0 dla innych ramek, -1 przy bledzie. */
static int poll_one_udp(int wait_ms, int *out_ack_seq) {
    fd_set rfds;
    struct timeval tv;
    struct timeval *ptv = NULL;

    if (out_ack_seq) {
        *out_ack_seq = -1;
    }

    FD_ZERO(&rfds);
    FD_SET(g_sock, &rfds);
    if (wait_ms >= 0) {
        tv.tv_sec = wait_ms / 1000;
        tv.tv_usec = (wait_ms % 1000) * 1000;
        ptv = &tv;
    }

    int rc = select(g_sock + 1, &rfds, NULL, NULL, ptv);
    if (rc < 0) {
        if (errno == EINTR) {
            return 0;
        }
        return -1;
    }
    if (rc == 0) {
        return 0;
    }

    uint8_t frame[LIP_MAX_FRAME];
    struct sockaddr_in from;
    socklen_t from_len = sizeof(from);
    ssize_t n = recvfrom(g_sock, frame, sizeof(frame), 0,
                         (struct sockaddr *)&from, &from_len);
    if (n < (ssize_t)LIP_HDR_LEN) {
        return 0;
    }

    lip_hdr_t h;
    if (lip_unpack_hdr(frame, &h) != 0) {
        return 0;
    }
    if (n < (ssize_t)(LIP_HDR_LEN + h.len)) {
        return 0;
    }

    if (h.type == LIP_TYPE_ACK) {
        if (out_ack_seq) {
            *out_ack_seq = (int)h.seq;
        }
        return 1;
    }

    /* Detekcja duplikatow z INE */
    int is_dup = (g_has_rx && h.seq == g_last_rx_seq);

    if (h.type == LIP_TYPE_CONFIG && h.len >= 3) {
        if (!is_dup) {
            memcpy(g_cfg_bytes, frame + LIP_HDR_LEN, 3);
            g_has_cfg = 1;
            g_last_rx_seq = h.seq;
            g_has_rx = 1;
        }
        if (h.flags & LIP_FLAG_ACK_REQ) {
            send_ack(h.seq);
        }
        return 0;
    }

    if (h.type == LIP_TYPE_DATA) {
        if (!is_dup) {
            if (rx_ring_push(h.port, frame + LIP_HDR_LEN, h.len) != 0) {
                /* Brak miejsca w kolejce - nie wysylamy ACK, INE zretransmituje */
                return 0;
            }
            g_last_rx_seq = h.seq;
            g_has_rx = 1;
        }
        if (h.flags & LIP_FLAG_ACK_REQ) {
            send_ack(h.seq);
        }
        return 0;
    }

    return 0;
}

static int lip_send_reliable(uint8_t type, uint8_t port, const uint8_t *payload, uint8_t len) {
    if (g_sock < 0 || len > LIP_MAX_PAYLOAD) {
        return -1;
    }

    uint8_t frame[LIP_MAX_FRAME];
    uint8_t seq = g_tx_seq++;
    lip_hdr_t h = {
        .ver = LIP_VERSION,
        .type = type,
        .flags = LIP_FLAG_ACK_REQ,
        .port = port,
        .seq = seq,
        .len = len
    };
    lip_pack_hdr(frame, &h);
    if (len > 0 && payload != NULL) {
        memcpy(frame + LIP_HDR_LEN, payload, len);
    }

    for (int attempt = 0; attempt <= LIP_MAX_RETRIES; attempt++) {
        if (attempt > 0) {
            h.flags = (uint8_t)(LIP_FLAG_ACK_REQ | LIP_FLAG_RETRANS);
            lip_pack_hdr(frame, &h);
        }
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
        close(g_sock);
        g_sock = -1;
        return -1;
    }

    memset(&g_ine_addr, 0, sizeof(g_ine_addr));
    g_ine_addr.sin_family = AF_INET;
    g_ine_addr.sin_port = htons(ine_port);
    if (inet_pton(AF_INET, ine_ip, &g_ine_addr.sin_addr) != 1) {
        fprintf(stderr, "Blad: niepoprawny adres IP INE: %s\n", ine_ip);
        close(g_sock);
        g_sock = -1;
        return -1;
    }

    g_tx_seq = 0;
    g_has_rx = 0;
    g_has_cfg = 0;
    g_rx_head = g_rx_tail = g_rx_count = 0;
    return 0;
}

void lip_close(void) {
    if (g_sock >= 0) {
        close(g_sock);
        g_sock = -1;
    }
}

int lip_register(uint8_t role, uint8_t *out_w, uint8_t *out_h, uint8_t *out_alp_addr) {
    uint8_t reg_payload[1] = { role };
    if (lip_send_reliable(LIP_TYPE_REG, LIP_PORT_NONE, reg_payload, 1) != 0) {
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

int lip_send_log(const char *text) {
    size_t len = strlen(text);
    if (len > LIP_MAX_PAYLOAD) {
        len = LIP_MAX_PAYLOAD;
    }
    return lip_send_reliable(LIP_TYPE_LOG, LIP_PORT_NONE, (const uint8_t *)text, (uint8_t)len);
}

int lip_recv_data(uint8_t *out_port, uint8_t *out_buf, uint8_t max_len, int timeout_ms) {
    if (g_rx_count > 0) {
        return rx_ring_pop(out_port, out_buf, max_len);
    }

    uint64_t deadline = (timeout_ms >= 0) ? (now_ms() + (uint64_t)timeout_ms) : 0;
    while (g_rx_count == 0) {
        int wait_ms = -1;
        if (timeout_ms >= 0) {
            uint64_t now = now_ms();
            if (now >= deadline) {
                return 0;
            }
            wait_ms = (int)(deadline - now);
        }
        if (poll_one_udp(wait_ms, NULL) < 0) {
            return -1;
        }
    }

    return rx_ring_pop(out_port, out_buf, max_len);
}
