#include "alp_linux.h"
#include "proto_alp.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
static uint16_t g_query_seq = 1;

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int read_line(char *buf, size_t sz) {
    while (fgets(buf, (int)sz, stdin) != NULL) {
        size_t len = strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
            buf[--len] = '\0';
        }
        if (len > 0) {
            return 1;
        }
    }
    return 0;
}

/* Parsuje adres ALP wezla CPU podany jako "x y" lub "0xXY" / "XY" (hex) */
static int parse_cpu_addr(const char *s, uint8_t *out_addr) {
    unsigned int x = 0, y = 0;
    if (sscanf(s, "%u %u", &x, &y) == 2) {
        if (x < g_w && y < g_h) {
            *out_addr = ALP_MAKE_ADDR(x, y);
            return 0;
        }
        return -1;
    }

    unsigned int raw = 0;
    if (sscanf(s, "0x%x", &raw) == 1 || sscanf(s, "0X%x", &raw) == 1 ||
        sscanf(s, "%x", &raw) == 1) {
        if (raw <= 0xEEU) {
            uint8_t ax = ALP_ADDR_X((uint8_t)raw);
            uint8_t ay = ALP_ADDR_Y((uint8_t)raw);
            if (ax < g_w && ay < g_h) {
                *out_addr = (uint8_t)raw;
                return 0;
            }
        }
    }
    return -1;
}

static void print_topology_info(void) {
    printf("\n--- Topologia 2D mesh %ux%u (%u wezlow CPU) ---\n", g_w, g_h, g_w * g_h);
    printf("Wezel I/O: adres ALP = 0x%02X (podlaczony do CPU(0,0) port 4)\n", ALP_ADDR_IO);
    printf("Dostepne wezly CPU:\n");
    for (uint8_t y = 0; y < g_h; y++) {
        printf("  ");
        for (uint8_t x = 0; x < g_w; x++) {
            uint8_t a = ALP_MAKE_ADDR(x, y);
            printf("CPU(%u,%u)=0x%02X  ", x, y, a);
        }
        printf("\n");
    }
}

static void demo_ping(void) {
    char line[128];
    print_topology_info();
    printf("Podaj adres docelowego CPU (np. '1 1' lub '0x11'): ");
    if (!read_line(line, sizeof(line))) return;

    uint8_t dst = 0;
    if (parse_cpu_addr(line, &dst) != 0) {
        printf("Blad: niepoprawny adres CPU dla siatki %ux%u.\n", g_w, g_h);
        return;
    }

    printf("Podaj opcjonalny tekst testowy (lub '-' dla domyslnego): ");
    if (!read_line(line, sizeof(line))) return;
    const char *msg = (strcmp(line, "-") == 0) ? "HELLO_PSIR_Z11" : line;
    size_t text_len = strlen(msg);
    if (text_len > 32) text_len = 32;

    uint8_t payload[ALP_MAX_PAYLOAD];
    uint16_t seq = g_ping_seq++;
    put_u16_be(payload, seq);
    memcpy(payload + 2, msg, text_len);

    uint64_t t0 = now_ms();
    printf("[IO] Wysylam ALP_PING seq=%u do CPU(%u,%u) [0x%02X]...\n",
           seq, ALP_ADDR_X(dst), ALP_ADDR_Y(dst), dst);

    if (alp_send(dst, ALP_MSG_PING, payload, (uint8_t)(2 + text_len)) != 0) {
        printf("[IO] Blad wysylania ALP_PING.\n");
        return;
    }

    alp_hdr_t rh;
    uint8_t rbuf[ALP_MAX_PAYLOAD + 1];
    int n = alp_recv(&rh, rbuf, ALP_MAX_PAYLOAD, RECV_TIMEOUT_MS);
    uint64_t t1 = now_ms();

    if (n < 2) {
        printf("[IO] Timeout lub blad odbioru odpowiedzi ALP_PONG (%d).\n", n);
        return;
    }
    uint16_t rseq = get_u16_be(rbuf);
    rbuf[n] = '\0';
    printf("[IO] Odebrano ALP_%s od 0x%02X (%u,%u): seq=%u, tekst=\"%s\", RTT=%llu ms\n",
           alp_msg_name(rh.type), rh.src, ALP_ADDR_X(rh.src), ALP_ADDR_Y(rh.src),
           rseq, (char *)(rbuf + 2), (unsigned long long)(t1 - t0));
}

static int wait_vq_ack(uint8_t expected_src, uint8_t expected_ack_type) {
    uint64_t deadline = now_ms() + RECV_TIMEOUT_MS;
    while (1) {
        uint64_t now = now_ms();
        if (now >= deadline) return -1;
        alp_hdr_t rh;
        uint8_t rbuf[ALP_MAX_PAYLOAD];
        int n = alp_recv(&rh, rbuf, sizeof(rbuf), (int)(deadline - now));
        if (n == -2) return -1;
        if (n >= 2 && rh.type == ALP_MSG_VQ_ACK && rh.src == expected_src &&
            rbuf[0] == expected_ack_type && rbuf[1] == 0) {
            return 0;
        }
    }
}

/* Rozdziela i wysyla cala ksiazke kodowa do wszystkich W*H wezlow CPU */
static int distribute_codebook(void) {
    uint16_t p = (uint16_t)g_w * (uint16_t)g_h;
    uint16_t base = g_codebook_n / p;
    uint16_t rem = g_codebook_n % p;

    printf("\n[VQ] Dystrybucja ksiazki kodowej N=%u na P=%u wezlow CPU...\n",
           g_codebook_n, p);

    for (uint16_t k = 0; k < p; k++) {
        uint8_t x = (uint8_t)(k % g_w);
        uint8_t y = (uint8_t)(k / g_w);
        uint8_t dst = ALP_MAKE_ADDR(x, y);
        uint16_t local_count = base + ((k < rem) ? 1U : 0U);
        uint16_t start_idx = k * base + ((k < rem) ? k : rem);

        uint8_t init_pay[6];
        put_u16_be(init_pay + 0, g_codebook_n);
        put_u16_be(init_pay + 2, start_idx);
        put_u16_be(init_pay + 4, local_count);

        if (alp_send(dst, ALP_MSG_VQ_INIT, init_pay, 6) != 0 ||
            wait_vq_ack(dst, ALP_VQ_ACK_INIT) != 0) {
            printf("[VQ] Blad inicjalizacji CPU(%u,%u)!\n", x, y);
            return -1;
        }

        uint16_t sent = 0;
        while (sent < local_count) {
            uint16_t rem_vec = (uint16_t)(local_count - sent);
            uint8_t chunk = (uint8_t)((rem_vec > (uint16_t)ALP_VQ_MAX_VEC_PER_PKT)
                                      ? (uint16_t)ALP_VQ_MAX_VEC_PER_PKT
                                      : rem_vec);
            uint8_t cb_pay[4 + ALP_VQ_MAX_VEC_PER_PKT * 4];
            put_u16_be(cb_pay + 0, sent);
            cb_pay[2] = chunk;
            cb_pay[3] = 0;
            for (uint8_t i = 0; i < chunk; i++) {
                uint16_t gidx = start_idx + sent + i;
                put_i16_be(cb_pay + 4 + i * 4,     g_codebook[gidx].x);
                put_i16_be(cb_pay + 4 + i * 4 + 2, g_codebook[gidx].y);
            }
            if (alp_send(dst, ALP_MSG_VQ_CODEBOOK, cb_pay, (uint8_t)(4 + chunk * 4)) != 0 ||
                wait_vq_ack(dst, ALP_VQ_ACK_CODEBOOK) != 0) {
                printf("[VQ] Blad wysylania fragmentu ksiazki kodowej do CPU(%u,%u)!\n", x, y);
                return -1;
            }
            sent = (uint16_t)(sent + chunk);
        }

        printf("  -> CPU(%u,%u) [0x%02X]: start_idx=%u, count=%u (OK)\n",
               x, y, dst, start_idx, local_count);
    }

    printf("[VQ] Dystrybucja zakonczona.\n");
    return 0;
}

static void run_vq_query(int16_t qx, int16_t qy) {
    if (g_codebook_n == 0) {
        printf("[VQ] Brak zaladowanej ksiazki kodowej!\n");
        return;
    }

    uint16_t p = (uint16_t)g_w * (uint16_t)g_h;
    uint16_t qid = g_query_seq++;

    uint8_t qpay[6];
    put_u16_be(qpay + 0, qid);
    put_i16_be(qpay + 2, qx);
    put_i16_be(qpay + 4, qy);

    printf("\n[VQ] Zapytanie #%u dla punktu (%d, %d)...\n", qid, qx, qy);
    for (uint16_t k = 0; k < p; k++) {
        uint8_t dst = ALP_MAKE_ADDR((uint8_t)(k % g_w), (uint8_t)(k / g_w));
        if (alp_send(dst, ALP_MSG_VQ_QUERY, qpay, 6) != 0) {
            printf("[VQ] Blad wysylania zapytania do 0x%02X!\n", dst);
            return;
        }
    }

    uint16_t best_idx = ALP_VQ_NO_IDX;
    uint32_t best_dist = ALP_VQ_NO_DIST;
    uint16_t received = 0;

    uint64_t deadline = now_ms() + RECV_TIMEOUT_MS * 2;
    while (received < p) {
        uint64_t now = now_ms();
        if (now >= deadline) {
            printf("[VQ] Timeout oczekiwania na wyniki czesciowe (%u/%u)!\n", received, p);
            return;
        }
        alp_hdr_t rh;
        uint8_t rbuf[ALP_MAX_PAYLOAD];
        int n = alp_recv(&rh, rbuf, sizeof(rbuf), (int)(deadline - now));
        if (n == -2) {
            printf("[VQ] Timeout oczekiwania na wyniki czesciowe (%u/%u)!\n", received, p);
            return;
        }
        if (n >= 8 && rh.type == ALP_MSG_VQ_RESULT) {
            uint16_t rqid = get_u16_be(rbuf + 0);
            if (rqid != qid) {
                continue;
            }
            uint16_t lidx = get_u16_be(rbuf + 2);
            uint32_t ldist = get_u32_be(rbuf + 4);
            received++;
            if (lidx == ALP_VQ_NO_IDX) {
                printf("  [Wynik posredni] CPU(%u,%u): brak lokalnych wektorow\n",
                       ALP_ADDR_X(rh.src), ALP_ADDR_Y(rh.src));
            } else {
                printf("  [Wynik posredni] CPU(%u,%u): best_idx=%u (%d, %d), dist^2=%lu\n",
                       ALP_ADDR_X(rh.src), ALP_ADDR_Y(rh.src),
                       lidx, g_codebook[lidx].x, g_codebook[lidx].y,
                       (unsigned long)ldist);
                if (ldist < best_dist || (ldist == best_dist && lidx < best_idx)) {
                    best_dist = ldist;
                    best_idx = lidx;
                }
            }
        }
    }

    printf("\n>>> WYNIK KONCOWY 2D VQ: najblizszy wektor ma indeks %u = (%d, %d), dist^2 = %lu <<<\n",
           best_idx, g_codebook[best_idx].x, g_codebook[best_idx].y,
           (unsigned long)best_dist);
}

static void demo_vq_manual(void) {
    char line[128];
    uint16_t max_n = (uint16_t)g_w * (uint16_t)g_h * ALP_VQ_MAX_LOCAL_VECTORS;
    if (max_n > MAX_TOTAL_CODEBOOK) max_n = MAX_TOTAL_CODEBOOK;

    printf("Podaj rozmiar ksiazki kodowej N (1..%u): ", max_n);
    if (!read_line(line, sizeof(line))) return;
    int n_val = atoi(line);
    if (n_val < 1 || n_val > (int)max_n) {
        printf("Blad: N musi byc z zakresu 1..%u.\n", max_n);
        return;
    }

    for (int i = 0; i < n_val; i++) {
        printf("  Wektor [%d] (x y, zakres %d..%d): ", i, ALP_VQ_COORD_MIN, ALP_VQ_COORD_MAX);
        if (!read_line(line, sizeof(line))) return;
        int vx = 0, vy = 0;
        if (sscanf(line, "%d %d", &vx, &vy) != 2 ||
            vx < ALP_VQ_COORD_MIN || vx > ALP_VQ_COORD_MAX ||
            vy < ALP_VQ_COORD_MIN || vy > ALP_VQ_COORD_MAX) {
            printf("Blad: niepoprawne wspolrzedne wektora.\n");
            return;
        }
        g_codebook[i].x = (int16_t)vx;
        g_codebook[i].y = (int16_t)vy;
    }
    g_codebook_n = (uint16_t)n_val;

    if (distribute_codebook() != 0) return;

    printf("Podaj punkt do kwantyzacji (x y): ");
    if (!read_line(line, sizeof(line))) return;
    int qx = 0, qy = 0;
    if (sscanf(line, "%d %d", &qx, &qy) != 2 ||
        qx < ALP_VQ_COORD_MIN || qx > ALP_VQ_COORD_MAX ||
        qy < ALP_VQ_COORD_MIN || qy > ALP_VQ_COORD_MAX) {
        printf("Blad: niepoprawne wspolrzedne punktu.\n");
        return;
    }
    run_vq_query((int16_t)qx, (int16_t)qy);
}

static void demo_vq_preset(void) {
    static const vec2_t preset[10] = {
        { -10, -10 }, { 0, 0 }, { 10, 10 }, { 20, 5 }, { -15, 8 },
        { 5, -12 },   { 100, 100 }, { -50, -50 }, { 3, 4 }, { 4, 3 }
    };
    g_codebook_n = 10;
    memcpy(g_codebook, preset, sizeof(preset));

    printf("\nZaladowano przykladowa ksiazke kodowa (N=10):\n");
    for (uint16_t i = 0; i < g_codebook_n; i++) {
        printf("  [%u] = (%d, %d)\n", i, g_codebook[i].x, g_codebook[i].y);
    }

    if (distribute_codebook() != 0) return;

    char line[128];
    printf("Podaj punkt do kwantyzacji (x y, np. '3 3' lub '18 6'): ");
    if (!read_line(line, sizeof(line))) return;
    int qx = 0, qy = 0;
    if (sscanf(line, "%d %d", &qx, &qy) != 2 ||
        qx < ALP_VQ_COORD_MIN || qx > ALP_VQ_COORD_MAX ||
        qy < ALP_VQ_COORD_MIN || qy > ALP_VQ_COORD_MAX) {
        printf("Blad: niepoprawne wspolrzedne punktu.\n");
        return;
    }
    run_vq_query((int16_t)qx, (int16_t)qy);
}

static void demo_vq_query_only(void) {
    if (g_codebook_n == 0) {
        printf("Najpierw zaladuj ksiazke kodowa (opcja 2 lub 3).\n");
        return;
    }
    char line[128];
    printf("Podaj kolejny punkt do kwantyzacji (x y): ");
    if (!read_line(line, sizeof(line))) return;
    int qx = 0, qy = 0;
    if (sscanf(line, "%d %d", &qx, &qy) != 2 ||
        qx < ALP_VQ_COORD_MIN || qx > ALP_VQ_COORD_MAX ||
        qy < ALP_VQ_COORD_MIN || qy > ALP_VQ_COORD_MAX) {
        printf("Blad: niepoprawne wspolrzedne punktu.\n");
        return;
    }
    run_vq_query((int16_t)qx, (int16_t)qy);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);

    const char *ine_ip = (argc >= 2) ? argv[1] : "127.0.0.1";
    uint16_t ine_port = (argc >= 3) ? (uint16_t)atoi(argv[2]) : 5000U;
    uint16_t local_port = (argc >= 4) ? (uint16_t)atoi(argv[3]) : 5099U;

    printf("=== I/O Node - Zespol Z11 (2D Mesh + 2D VQ) ===\n");
    printf("Laczenie z INE (%s:%u) z portu lokalnego %u...\n",
           ine_ip, ine_port, local_port);

    if (alp_io_init(ine_ip, ine_port, local_port, &g_w, &g_h) != 0) {
        fprintf(stderr, "Nie udalo sie polaczyc z INE.\n");
        return 1;
    }

    printf("Polaczono! Siatka 2D mesh: %ux%u (%u wezlow CPU).\n",
           g_w, g_h, (unsigned int)g_w * g_h);
    alp_log("I/O node gotowy do pracy.");

    char line[128];
    while (1) {
        printf("\n=== MENU I/O NODE ===\n");
        printf("1. [Demo 1] Wyslij pakiet testowy ALP (PING -> PONG) do wybranego CPU\n");
        printf("2. [Demo 2] 2D VQ: podaj wlasna ksiazke kodowa i punkt (x, y)\n");
        printf("3. [Demo 2] 2D VQ: uzyj przykladowej ksiazki kodowej (N=10) i podaj (x, y)\n");
        printf("4. [Demo 2] 2D VQ: kwantyzuj kolejny punkt (x, y) na biezacej ksiazce\n");
        printf("5. Wyswietl adresy ALP i topologie siatki\n");
        printf("0. Wyjscie\n");
        printf("Wybor: ");

        if (!read_line(line, sizeof(line))) {
            break;
        }
        int choice = atoi(line);
        switch (choice) {
            case 1: demo_ping(); break;
            case 2: demo_vq_manual(); break;
            case 3: demo_vq_preset(); break;
            case 4: demo_vq_query_only(); break;
            case 5: print_topology_info(); break;
            case 0:
                alp_io_close();
                printf("Zakonczono I/O node.\n");
                return 0;
            default:
                printf("Nieznana opcja.\n");
                break;
        }
    }

    alp_io_close();
    return 0;
}
