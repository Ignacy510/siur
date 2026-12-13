#include "alp_linux.h"
#include "proto_alp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TOTAL_CODEBOOK 256
#define RECV_TIMEOUT_MS    5000

typedef struct {
    int16_t x;
    int16_t y;
} vec2_t;

static uint8_t g_w = 0;
static uint8_t g_h = 0;
static vec2_t g_codebook[MAX_TOTAL_CODEBOOK];
static uint16_t g_codebook_n = 0;
static uint16_t g_ping_seq = 1;

static int read_line(char *buf, size_t sz) {
    while (fgets(buf, (int)sz, stdin) != NULL) {
        size_t len = strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
            buf[--len] = '\0';
        }
        if (len > 0) return 1;
    }
    return 0;
}

static int read_point(const char *prompt, int16_t *out_x, int16_t *out_y) {
    char line[128];
    int vx = 0, vy = 0;
    printf("%s", prompt);
    if (!read_line(line, sizeof(line)) || sscanf(line, "%d %d", &vx, &vy) != 2 ||
        vx < ALP_VQ_COORD_MIN || vx > ALP_VQ_COORD_MAX ||
        vy < ALP_VQ_COORD_MIN || vy > ALP_VQ_COORD_MAX) {
        printf("Blad: podaj dwie liczby z zakresu %d..%d.\n",
               ALP_VQ_COORD_MIN, ALP_VQ_COORD_MAX);
        return -1;
    }
    *out_x = (int16_t)vx;
    *out_y = (int16_t)vy;
    return 0;
}

static void print_topology_info(void) {
    printf("\n--- Topologia 2D mesh %ux%u (%u wezlow CPU) ---\n", g_w, g_h, g_w * g_h);
    printf("Wezel I/O: 0x%02X -> CPU(0,0)\n", ALP_ADDR_IO);
    for (uint8_t y = 0; y < g_h; y++) {
        printf("  ");
        for (uint8_t x = 0; x < g_w; x++) {
            printf("CPU(%u,%u)=0x%02X  ", x, y, ALP_MAKE_ADDR(x, y));
        }
        printf("\n");
    }
}

static void demo_ping(void) {
    char line[128];
    printf("Podaj adres CPU w hex (np. 0x11): ");
    if (!read_line(line, sizeof(line))) return;

    unsigned int raw = 0;
    if (sscanf(line, "%x", &raw) != 1 || raw > 0xEEU ||
        ALP_ADDR_X((uint8_t)raw) >= g_w || ALP_ADDR_Y((uint8_t)raw) >= g_h) {
        printf("Blad: niepoprawny adres CPU dla siatki %ux%u.\n", g_w, g_h);
        return;
    }

    uint8_t dst = (uint8_t)raw;
    uint16_t seq = g_ping_seq++;
    uint8_t payload[2];
    put_u16_be(payload, seq);

    printf("[IO] Wysylam ALP_PING seq=%u do CPU(%u,%u) [0x%02X]...\n",
           seq, ALP_ADDR_X(dst), ALP_ADDR_Y(dst), dst);
    if (alp_send(dst, ALP_MSG_PING, payload, sizeof(payload)) != 0) {
        printf("[IO] Blad wysylania ALP_PING.\n");
        return;
    }

    alp_hdr_t rh;
    uint8_t rbuf[ALP_MAX_PAYLOAD];
    int n = alp_recv(&rh, rbuf, sizeof(rbuf), RECV_TIMEOUT_MS);
    if (n < 2 || rh.type != ALP_MSG_PONG) {
        printf("[IO] Timeout lub blad odbioru ALP_PONG (%d).\n", n);
        return;
    }
    printf("[IO] Odebrano ALP_PONG od CPU(%u,%u) [0x%02X], seq=%u\n",
           ALP_ADDR_X(rh.src), ALP_ADDR_Y(rh.src), rh.src, get_u16_be(rbuf));
}

static void demo_vq_load(void) {
    char line[128];
    uint16_t p = (uint16_t)g_w * (uint16_t)g_h;
    uint16_t max_n = p * ALP_VQ_MAX_LOCAL_VECTORS;
    if (max_n > MAX_TOTAL_CODEBOOK) max_n = MAX_TOTAL_CODEBOOK;

    printf("Podaj rozmiar ksiazki kodowej N (1..%u): ", max_n);
    if (!read_line(line, sizeof(line))) return;
    int n_val = atoi(line);
    if (n_val < 1 || n_val > (int)max_n) {
        printf("Blad: N musi byc z zakresu 1..%u.\n", max_n);
        return;
    }

    for (int i = 0; i < n_val; i++) {
        char prompt[48];
        snprintf(prompt, sizeof(prompt), "  Wektor [%d] (x y): ", i);
        if (read_point(prompt, &g_codebook[i].x, &g_codebook[i].y) != 0) return;
    }
    g_codebook_n = (uint16_t)n_val;

    uint16_t base = g_codebook_n / p;
    uint16_t rem = g_codebook_n % p;
    printf("\n[VQ] Dystrybucja N=%u wektorow na P=%u wezlow CPU...\n", g_codebook_n, p);

    for (uint16_t k = 0; k < p; k++) {
        uint8_t x = (uint8_t)(k % g_w);
        uint8_t y = (uint8_t)(k / g_w);
        uint8_t dst = ALP_MAKE_ADDR(x, y);
        uint8_t cnt = (uint8_t)(base + ((k < rem) ? 1U : 0U));
        uint16_t start_idx = k * base + ((k < rem) ? k : rem);

        uint8_t cb_pay[3 + ALP_VQ_MAX_LOCAL_VECTORS * 4];
        put_u16_be(cb_pay + 0, start_idx);
        cb_pay[2] = cnt;
        for (uint8_t i = 0; i < cnt; i++) {
            put_i16_be(cb_pay + 3 + i * 4,     g_codebook[start_idx + i].x);
            put_i16_be(cb_pay + 3 + i * 4 + 2, g_codebook[start_idx + i].y);
        }

        alp_hdr_t rh;
        if (alp_send(dst, ALP_MSG_VQ_DATA, cb_pay, (uint8_t)(3 + cnt * 4)) != 0 ||
            alp_recv(&rh, NULL, 0, RECV_TIMEOUT_MS) < 0 ||
            rh.type != ALP_MSG_VQ_ACK || rh.src != dst) {
            printf("[VQ] Blad wysylania ksiazki kodowej do CPU(%u,%u)!\n", x, y);
            return;
        }
        printf("  -> CPU(%u,%u) [0x%02X]: start=%u, count=%u (OK)\n", x, y, dst, start_idx, cnt);
    }
    printf("[VQ] Ksiazka kodowa zaladowana.\n");
}

static void demo_vq_query(void) {
    if (g_codebook_n == 0) {
        printf("[VQ] Najpierw wczytaj ksiazke kodowa (opcja 2).\n");
        return;
    }

    int16_t qx = 0, qy = 0;
    if (read_point("Podaj punkt do kwantyzacji (x y): ", &qx, &qy) != 0) return;

    uint16_t p = (uint16_t)g_w * (uint16_t)g_h;
    uint8_t qpay[4];
    put_i16_be(qpay + 0, qx);
    put_i16_be(qpay + 2, qy);

    printf("\n[VQ] Zapytanie dla punktu (%d, %d)...\n", qx, qy);
    for (uint16_t k = 0; k < p; k++) {
        uint8_t dst = ALP_MAKE_ADDR((uint8_t)(k % g_w), (uint8_t)(k / g_w));
        if (alp_send(dst, ALP_MSG_VQ_QUERY, qpay, sizeof(qpay)) != 0) {
            printf("[VQ] Blad wysylania zapytania do 0x%02X!\n", dst);
            return;
        }
    }

    uint16_t best_idx = ALP_VQ_NO_IDX;
    uint32_t best_dist = ALP_VQ_NO_DIST;
    uint16_t received = 0;

    while (received < p) {
        alp_hdr_t rh;
        uint8_t rbuf[ALP_MAX_PAYLOAD];
        int n = alp_recv(&rh, rbuf, sizeof(rbuf), RECV_TIMEOUT_MS * 2);
        if (n < 0) {
            printf("[VQ] Timeout oczekiwania na wyniki czesciowe (%u/%u)!\n", received, p);
            return;
        }
        if (n >= 6 && rh.type == ALP_MSG_VQ_RESULT) {
            uint16_t lidx = get_u16_be(rbuf + 0);
            uint32_t ldist = get_u32_be(rbuf + 2);
            received++;
            if (lidx == ALP_VQ_NO_IDX || lidx >= g_codebook_n) {
                printf("  [Wynik posredni] CPU(%u,%u): brak lokalnych wektorow\n",
                       ALP_ADDR_X(rh.src), ALP_ADDR_Y(rh.src));
            } else {
                printf("  [Wynik posredni] CPU(%u,%u): idx=%u (%d, %d), dist^2=%lu\n",
                       ALP_ADDR_X(rh.src), ALP_ADDR_Y(rh.src),
                       lidx, g_codebook[lidx].x, g_codebook[lidx].y, (unsigned long)ldist);
                if (ldist < best_dist || (ldist == best_dist && lidx < best_idx)) {
                    best_dist = ldist;
                    best_idx = lidx;
                }
            }
        }
    }

    if (best_idx < g_codebook_n) {
        printf("\n>>> WYNIK KONCOWY 2D VQ: indeks %u = (%d, %d), dist^2 = %lu <<<\n",
               best_idx, g_codebook[best_idx].x, g_codebook[best_idx].y,
               (unsigned long)best_dist);
    }
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);

    const char *ine_ip = (argc >= 2) ? argv[1] : "127.0.0.1";
    uint16_t ine_port = (argc >= 3) ? (uint16_t)atoi(argv[2]) : 5000U;
    uint16_t local_port = (argc >= 4) ? (uint16_t)atoi(argv[3]) : 5099U;

    printf("=== I/O Node - Zespol Z11 (2D Mesh + 2D VQ) ===\n");
    if (alp_io_init(ine_ip, ine_port, local_port, &g_w, &g_h) != 0) {
        fprintf(stderr, "Nie udalo sie polaczyc z INE.\n");
        return 1;
    }

    print_topology_info();

    char line[128];
    while (1) {
        printf("\n=== MENU I/O NODE ===\n");
        printf("1. [Etap 1] Wyslij pakiet testowy ALP (PING -> PONG) do wybranego CPU\n");
        printf("2. [Etap 2] 2D VQ: wczytaj i rozeslij ksiazke kodowa\n");
        printf("3. [Etap 2] 2D VQ: kwantyzuj punkt (x, y)\n");
        printf("0. Wyjscie\n");
        printf("Wybor: ");

        if (!read_line(line, sizeof(line))) break;
        switch (atoi(line)) {
            case 1: demo_ping(); break;
            case 2: demo_vq_load(); break;
            case 3: demo_vq_query(); break;
            case 0: return 0;
            default: printf("Nieznana opcja.\n"); break;
        }
    }

    return 0;
}
