#include "proto_lip.h"
#include "proto_alp.h"

#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAX_CPU_NODES     64
#define MAX_NODES         (MAX_CPU_NODES + 1)
#define TX_Q_CAP          32
#define INE_RETRANS_MS    350U
#define INE_MAX_RETRIES   15U

typedef struct {
    uint8_t type;
    uint8_t port;
    uint8_t len;
    uint8_t payload[LIP_MAX_PAYLOAD];
} tx_item_t;

typedef struct {
    int used;
    uint8_t role;       /* LIP_ROLE_CPU lub LIP_ROLE_IO */
    uint8_t x;
    uint8_t y;
    uint8_t alp_addr;
    struct sockaddr_in addr;

    uint8_t next_tx_seq;
    uint8_t last_rx_seq;
    int has_rx;

    tx_item_t q[TX_Q_CAP];
    int q_head;
    int q_tail;
    int q_count;

    int in_flight;
    uint8_t in_flight_seq;
    uint64_t last_sent_ms;
    unsigned int retries;
} node_state_t;

typedef struct {
    unsigned long total_frames;
    unsigned long total_bytes;
    unsigned long total_acks;
    unsigned long retrans_in;
    unsigned long retrans_out;
} ine_metrics_t;

static volatile sig_atomic_t g_running = 1;
static int g_sock = -1;
static uint8_t g_mesh_w = 0;
static uint8_t g_mesh_h = 0;
static int g_setup_done = 0;

static node_state_t g_nodes[MAX_NODES];
static int g_num_nodes = 0;
static int g_num_cpus = 0;
static int g_io_idx = -1;
static int g_cpu_grid[16][16];
static ine_metrics_t g_metrics;

static void handle_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void format_node_label(int idx, char *buf, size_t sz) {
    if (idx < 0 || idx >= g_num_nodes) {
        snprintf(buf, sz, "UNK");
        return;
    }
    if (g_nodes[idx].role == LIP_ROLE_IO) {
        snprintf(buf, sz, "IO(0xFF)");
    } else {
        snprintf(buf, sz, "CPU(%u,%u/0x%02X)",
                 g_nodes[idx].x, g_nodes[idx].y, g_nodes[idx].alp_addr);
    }
}

static int find_node_by_addr(const struct sockaddr_in *sa) {
    for (int i = 0; i < g_num_nodes; i++) {
        if (g_nodes[i].addr.sin_addr.s_addr == sa->sin_addr.s_addr &&
            g_nodes[i].addr.sin_port == sa->sin_port) {
            return i;
        }
    }
    return -1;
}

static void send_ack(int idx, uint8_t seq) {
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
           (struct sockaddr *)&g_nodes[idx].addr, sizeof(g_nodes[idx].addr));
}

static void transmit_head(int idx, uint8_t extra_flags, uint64_t now) {
    node_state_t *n = &g_nodes[idx];
    if (n->q_count <= 0) {
        return;
    }
    tx_item_t *it = &n->q[n->q_head];
    uint8_t frame[LIP_MAX_FRAME];
    lip_hdr_t h = {
        .ver = LIP_VERSION,
        .type = it->type,
        .flags = (uint8_t)(LIP_FLAG_ACK_REQ | extra_flags),
        .port = it->port,
        .seq = n->in_flight_seq,
        .len = it->len
    };
    lip_pack_hdr(frame, &h);
    if (it->len > 0) {
        memcpy(frame + LIP_HDR_LEN, it->payload, it->len);
    }
    sendto(g_sock, frame, (size_t)(LIP_HDR_LEN + it->len), 0,
           (struct sockaddr *)&n->addr, sizeof(n->addr));
    n->last_sent_ms = now;
}

static void tx_pump(int idx, uint64_t now) {
    node_state_t *n = &g_nodes[idx];
    if (!n->in_flight && n->q_count > 0) {
        n->in_flight = 1;
        n->in_flight_seq = n->next_tx_seq;
        n->retries = 0;
        transmit_head(idx, 0, now);
    }
}

static int tx_enqueue(int idx, uint8_t type, uint8_t port,
                      const uint8_t *payload, uint8_t len, uint64_t now) {
    node_state_t *n = &g_nodes[idx];
    if (n->q_count >= TX_Q_CAP || len > LIP_MAX_PAYLOAD) {
        return -1;
    }
    tx_item_t *it = &n->q[n->q_tail];
    it->type = type;
    it->port = port;
    it->len = len;
    if (len > 0 && payload != NULL) {
        memcpy(it->payload, payload, len);
    }
    n->q_tail = (n->q_tail + 1) % TX_Q_CAP;
    n->q_count++;
    tx_pump(idx, now);
    return 0;
}

/*
 * Emulacja lacza w topologii 2D mesh (wylacznie na poziomie LIP!).
 * INE nie wykonuje routingu ALP - wyznacza wezel docelowy i port docelowy
 * wylacznie na podstawie wezla zrodlowego oraz portu zrodlowego ramki LIP.
 */
static int resolve_link(int src_idx, uint8_t src_port, int *dst_idx, uint8_t *dst_port) {
    node_state_t *src = &g_nodes[src_idx];
    if (src->role == LIP_ROLE_IO) {
        if (src_port != 0U) {
            return -1;
        }
        *dst_idx = g_cpu_grid[0][0];
        *dst_port = LIP_PORT_IO;
        return (*dst_idx >= 0) ? 0 : -1;
    }

    int sx = (int)src->x;
    int sy = (int)src->y;

    switch (src_port) {
        case LIP_PORT_N:
            if (sy <= 0) return -1;
            *dst_idx = g_cpu_grid[sy - 1][sx];
            *dst_port = LIP_PORT_S;
            return 0;
        case LIP_PORT_E:
            if (sx + 1 >= (int)g_mesh_w) return -1;
            *dst_idx = g_cpu_grid[sy][sx + 1];
            *dst_port = LIP_PORT_W;
            return 0;
        case LIP_PORT_S:
            if (sy + 1 >= (int)g_mesh_h) return -1;
            *dst_idx = g_cpu_grid[sy + 1][sx];
            *dst_port = LIP_PORT_N;
            return 0;
        case LIP_PORT_W:
            if (sx <= 0) return -1;
            *dst_idx = g_cpu_grid[sy][sx - 1];
            *dst_port = LIP_PORT_E;
            return 0;
        case LIP_PORT_IO:
            if (sx != 0 || sy != 0 || g_io_idx < 0) return -1;
            *dst_idx = g_io_idx;
            *dst_port = 0U;
            return 0;
        default:
            return -1;
    }
}

static void start_mesh_if_ready(uint64_t now) {
    int expected_cpus = (int)g_mesh_w * (int)g_mesh_h;
    if (g_setup_done || g_num_cpus < expected_cpus || g_io_idx < 0) {
        return;
    }
    g_setup_done = 1;
    printf("\n[SETUP] Zarejestrowano wszystkie wezly (%d CPU + 1 I/O). Rozsylam konfiguracje LIP_CONFIG...\n",
           expected_cpus);
    for (int i = 0; i < g_num_nodes; i++) {
        uint8_t cfg[3] = { g_mesh_w, g_mesh_h, g_nodes[i].alp_addr };
        tx_enqueue(i, LIP_TYPE_CONFIG, LIP_PORT_NONE, cfg, 3, now);
    }
    printf("[SETUP] Siatka 2D mesh %ux%u aktywna. Oczekuje na ruch LIP/ALP.\n\n",
           g_mesh_w, g_mesh_h);
}

static void handle_reg(const struct sockaddr_in *from, const lip_hdr_t *h,
                       const uint8_t *payload, uint64_t now) {
    if (h->len < 1) {
        return;
    }
    int existing = find_node_by_addr(from);
    if (existing >= 0) {
        if (h->flags & LIP_FLAG_ACK_REQ) {
            send_ack(existing, h->seq);
        }
        return;
    }

    uint8_t role = payload[0];
    int expected_cpus = (int)g_mesh_w * (int)g_mesh_h;
    if (g_num_nodes >= MAX_NODES) {
        fprintf(stderr, "[WARN] Przekroczono maksymalna liczbe wezlow!\n");
        return;
    }
    if (role == LIP_ROLE_CPU && g_num_cpus >= expected_cpus) {
        fprintf(stderr, "[WARN] Nadmiarowa rejestracja CPU zignorowana.\n");
        return;
    }
    if (role == LIP_ROLE_IO && g_io_idx >= 0) {
        fprintf(stderr, "[WARN] Nadmiarowa rejestracja I/O zignorowana.\n");
        return;
    }

    int idx = g_num_nodes++;
    node_state_t *n = &g_nodes[idx];
    memset(n, 0, sizeof(*n));
    n->used = 1;
    n->role = role;
    n->addr = *from;
    n->last_rx_seq = h->seq;
    n->has_rx = 1;

    if (role == LIP_ROLE_CPU) {
        n->x = (uint8_t)(g_num_cpus % g_mesh_w);
        n->y = (uint8_t)(g_num_cpus / g_mesh_w);
        n->alp_addr = ALP_MAKE_ADDR(n->x, n->y);
        g_cpu_grid[n->y][n->x] = idx;
        g_num_cpus++;
    } else {
        n->x = 0xFF;
        n->y = 0xFF;
        n->alp_addr = ALP_ADDR_IO;
        g_io_idx = idx;
    }

    if (h->flags & LIP_FLAG_ACK_REQ) {
        send_ack(idx, h->seq);
    }

    char lbl[32];
    format_node_label(idx, lbl, sizeof(lbl));
    printf("[SETUP] Rejestracja %s z %s:%u (CPU: %d/%d, I/O: %d/1)\n",
           lbl, inet_ntoa(from->sin_addr), ntohs(from->sin_port),
           g_num_cpus, expected_cpus, (g_io_idx >= 0) ? 1 : 0);

    start_mesh_if_ready(now);
}

static void handle_frame(const struct sockaddr_in *from, const uint8_t *buf,
                         ssize_t nbytes, uint64_t now) {
    if (nbytes < (ssize_t)LIP_HDR_LEN) {
        return;
    }
    lip_hdr_t h;
    if (lip_unpack_hdr(buf, &h) != 0) {
        return;
    }
    if (nbytes < (ssize_t)(LIP_HDR_LEN + h.len)) {
        return;
    }

    const uint8_t *payload = buf + LIP_HDR_LEN;

    if (h.type == LIP_TYPE_REG) {
        handle_reg(from, &h, payload, now);
        return;
    }

    int idx = find_node_by_addr(from);
    if (idx < 0) {
        return;
    }

    node_state_t *src = &g_nodes[idx];

    if (h.type == LIP_TYPE_ACK) {
        if (src->in_flight && h.seq == src->in_flight_seq) {
            src->q_head = (src->q_head + 1) % TX_Q_CAP;
            src->q_count--;
            src->next_tx_seq++;
            src->in_flight = 0;
            g_metrics.total_acks++;
            tx_pump(idx, now);
        }
        return;
    }

    if (h.flags & LIP_FLAG_RETRANS) {
        g_metrics.retrans_in++;
    }

    int is_dup = (src->has_rx && h.seq == src->last_rx_seq);
    if (!is_dup) {
        src->last_rx_seq = h.seq;
        src->has_rx = 1;
    }

    if (h.flags & LIP_FLAG_ACK_REQ) {
        send_ack(idx, h.seq);
    }

    if (is_dup) {
        return;
    }

    if (h.type == LIP_TYPE_LOG) {
        char lbl[32];
        char msg[LIP_MAX_PAYLOAD + 1];
        format_node_label(idx, lbl, sizeof(lbl));
        memcpy(msg, payload, h.len);
        msg[h.len] = '\0';
        printf("[LOG %s] %s\n", lbl, msg);
        return;
    }

    if (h.type == LIP_TYPE_DATA) {
        if (!g_setup_done) {
            return;
        }
        int dst_idx = -1;
        uint8_t dst_port = 0;
        if (resolve_link(idx, h.port, &dst_idx, &dst_port) != 0) {
            char slbl[32];
            format_node_label(idx, slbl, sizeof(slbl));
            printf("[DROP] Niepodlaczony port %u na wezle %s!\n", h.port, slbl);
            return;
        }

        g_metrics.total_frames++;
        g_metrics.total_bytes += h.len;
        double avg = (double)g_metrics.total_bytes / (double)g_metrics.total_frames;

        char slbl[32], dlbl[32];
        format_node_label(idx, slbl, sizeof(slbl));
        format_node_label(dst_idx, dlbl, sizeof(dlbl));

        alp_hdr_t ah;
        if (h.len >= ALP_HDR_LEN && alp_unpack_hdr(payload, &ah) == 0) {
            printf("[HOP #%lu] %s:p%u -> %s:p%u | ALP 0x%02X->0x%02X type=%s ttl=%u len=%u | msgs=%lu avg=%.1f B\n",
                   g_metrics.total_frames, slbl, h.port, dlbl, dst_port,
                   ah.src, ah.dst, alp_msg_name(ah.type), ah.ttl, h.len,
                   g_metrics.total_frames, avg);
        } else {
            printf("[HOP #%lu] %s:p%u -> %s:p%u | len=%u | msgs=%lu avg=%.1f B\n",
                   g_metrics.total_frames, slbl, h.port, dlbl, dst_port,
                   h.len, g_metrics.total_frames, avg);
        }

        if (tx_enqueue(dst_idx, LIP_TYPE_DATA, dst_port, payload, h.len, now) != 0) {
            printf("[WARN] Przepelnienie kolejki nadawczej dla %s!\n", dlbl);
        }
    }
}

static void check_retransmissions(uint64_t now) {
    for (int i = 0; i < g_num_nodes; i++) {
        node_state_t *n = &g_nodes[i];
        if (n->in_flight && (now - n->last_sent_ms >= INE_RETRANS_MS)) {
            if (n->retries >= INE_MAX_RETRIES) {
                char lbl[32];
                format_node_label(i, lbl, sizeof(lbl));
                fprintf(stderr, "[ERR] Przekroczono limit retransmisji do %s - porzucam ramke.\n", lbl);
                n->q_head = (n->q_head + 1) % TX_Q_CAP;
                n->q_count--;
                n->next_tx_seq++;
                n->in_flight = 0;
                tx_pump(i, now);
            } else {
                n->retries++;
                g_metrics.retrans_out++;
                transmit_head(i, LIP_FLAG_RETRANS, now);
            }
        }
    }
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGINT, handle_sig);
    signal(SIGTERM, handle_sig);

    int w = 0, h = 0;
    uint16_t udp_port = 5000;

    if (argc >= 3) {
        w = atoi(argv[1]);
        h = atoi(argv[2]);
        if (argc >= 4) {
            udp_port = (uint16_t)atoi(argv[3]);
        }
    } else {
        printf("Podaj wymiary siatki 2D mesh (W H, np. 2 2): ");
        if (scanf("%d %d", &w, &h) != 2) {
            fprintf(stderr, "Blad odczytu wymiarow.\n");
            return 1;
        }
        if (argc == 2) {
            udp_port = (uint16_t)atoi(argv[1]);
        }
    }

    if (w < 1 || h < 1 || w > 14 || h > 14 || (w * h) > MAX_CPU_NODES) {
        fprintf(stderr, "Niepoprawne wymiary siatki %dx%d (max %d CPU, max 14x14).\n",
                w, h, MAX_CPU_NODES);
        return 1;
    }

    g_mesh_w = (uint8_t)w;
    g_mesh_h = (uint8_t)h;
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            g_cpu_grid[y][x] = -1;
        }
    }

    g_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_sock < 0) {
        perror("socket");
        return 1;
    }

    int opt = 1;
    setsockopt(g_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    bind_addr.sin_port = htons(udp_port);

    if (bind(g_sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        perror("bind");
        close(g_sock);
        return 1;
    }

    printf("=== INE (Interconnection Network Emulator) - Zespol Z11 ===\n");
    printf("Topologia: 2D mesh %ux%u (%u wezlow CPU + 1 wezel I/O)\n",
           g_mesh_w, g_mesh_h, g_mesh_w * g_mesh_h);
    printf("Nasluchiwanie na porcie UDP %u. Oczekiwanie na rejestracje...\n", udp_port);

    while (g_running) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(g_sock, &rfds);
        struct timeval tv = { .tv_sec = 0, .tv_usec = 20000 };

        int rc = select(g_sock + 1, &rfds, NULL, NULL, &tv);
        uint64_t now = now_ms();

        if (rc > 0 && FD_ISSET(g_sock, &rfds)) {
            uint8_t buf[LIP_MAX_FRAME];
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            ssize_t n = recvfrom(g_sock, buf, sizeof(buf), 0,
                                 (struct sockaddr *)&from, &from_len);
            if (n > 0) {
                handle_frame(&from, buf, n, now);
            }
        }
        check_retransmissions(now);
    }

    printf("\n=== INE ZAMKNIETY | Podsumowanie metryk ===\n");
    printf("Przeslane ramki LIP_DATA: %lu\n", g_metrics.total_frames);
    if (g_metrics.total_frames > 0) {
        printf("Srednia dlugosc pakietu ALP: %.2f B\n",
               (double)g_metrics.total_bytes / (double)g_metrics.total_frames);
    }
    printf("ACK odebrane: %lu | Retransmisje (wezly/INE): %lu / %lu\n",
           g_metrics.total_acks, g_metrics.retrans_in, g_metrics.retrans_out);

    close(g_sock);
    return 0;
}
