#include "lip_avr.h"

#include <Arduino.h>
#include <ZsutDhcp.h>
#include <ZsutEthernet.h>
#include <ZsutEthernetUdp.h>
#include <ZsutFeatures.h>
#include <string.h>

#define LIP_AVR_RX_SLOTS   2U
#define LIP_ACK_TIMEOUT_MS 400UL
#define LIP_MAX_RETRIES    12U

typedef struct {
    uint8_t port;
    uint8_t len;
    uint8_t data[LIP_MAX_PAYLOAD];
} lip_rx_slot_t;

static ZsutEthernetUDP Udp;
static ZsutIPAddress g_ine_ip;
static uint16_t g_ine_port = 5000;

static uint8_t g_tx_seq = 0;
static uint8_t g_last_rx_seq = 0;
static uint8_t g_has_rx = 0;

/* 2-slotowy bufor kolowy na ramki DATA odebrane podczas oczekiwania na ACK */
static lip_rx_slot_t g_rx_ring[LIP_AVR_RX_SLOTS];
static uint8_t g_rx_head = 0;
static uint8_t g_rx_tail = 0;
static uint8_t g_rx_count = 0;

static uint8_t g_has_cfg = 0;
static uint8_t g_cfg_bytes[3];

static void send_ack(uint8_t seq) {
    uint8_t buf[LIP_HDR_LEN];
    lip_hdr_t h;
    h.ver   = LIP_VERSION;
    h.type  = LIP_TYPE_ACK;
    h.flags = 0;
    h.port  = LIP_PORT_NONE;
    h.seq   = seq;
    h.len   = 0;
    lip_pack_hdr(buf, &h);

    Udp.beginPacket(g_ine_ip, g_ine_port);
    Udp.write(buf, LIP_HDR_LEN);
    Udp.endPacket();
}

static int rx_push(uint8_t port, const uint8_t *data, uint8_t len) {
    if (g_rx_count >= LIP_AVR_RX_SLOTS) {
        return -1;
    }
    lip_rx_slot_t *s = &g_rx_ring[g_rx_tail];
    s->port = port;
    s->len = len;
    if (len > 0) {
        memcpy(s->data, data, len);
    }
    g_rx_tail = (uint8_t)((g_rx_tail + 1U) % LIP_AVR_RX_SLOTS);
    g_rx_count++;
    return 0;
}

static uint8_t rx_pop(uint8_t *out_port, uint8_t *out_buf, uint8_t max_len) {
    if (g_rx_count == 0) {
        return 0;
    }
    lip_rx_slot_t *s = &g_rx_ring[g_rx_head];
    uint8_t n = (s->len <= max_len) ? s->len : max_len;
    if (out_port) {
        *out_port = s->port;
    }
    if (n > 0) {
        memcpy(out_buf, s->data, n);
    }
    g_rx_head = (uint8_t)((g_rx_head + 1U) % LIP_AVR_RX_SLOTS);
    g_rx_count--;
    return n;
}

/* Sprawdza czy w ZsutEthernetUDP czeka datagram; jesli to ACK, zwraca 1 */
static int poll_one_udp(int16_t *out_ack_seq) {
    if (out_ack_seq) {
        *out_ack_seq = -1;
    }
    int pkt_size = Udp.parsePacket();
    if (pkt_size <= 0) {
        return 0;
    }

    uint8_t frame[LIP_MAX_FRAME];
    int n = Udp.read(frame, sizeof(frame));
    /* Doczytanie ewentualnego nadmiaru bajtow z datagramu (zamiast Udp.flush()) */
    while (Udp.parsePacket() > 0) {
        (void)Udp.read();
    }

    if (n < (int)LIP_HDR_LEN) {
        return 0;
    }
    lip_hdr_t h;
    if (lip_unpack_hdr(frame, &h) != 0) {
        return 0;
    }
    if (n < (int)(LIP_HDR_LEN + h.len)) {
        return 0;
    }

    if (h.type == LIP_TYPE_ACK) {
        if (out_ack_seq) {
            *out_ack_seq = (int16_t)h.seq;
        }
        return 1;
    }

    uint8_t is_dup = (g_has_rx && h.seq == g_last_rx_seq) ? 1U : 0U;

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
            if (rx_push(h.port, frame + LIP_HDR_LEN, h.len) != 0) {
                /* Bufor pelny: nie wysylamy ACK, INE zretransmituje ramke */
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
    if (len > LIP_MAX_PAYLOAD) {
        return -1;
    }

    uint8_t frame[LIP_MAX_FRAME];
    uint8_t seq = g_tx_seq++;
    lip_hdr_t h;
    h.ver   = LIP_VERSION;
    h.type  = type;
    h.flags = LIP_FLAG_ACK_REQ;
    h.port  = port;
    h.seq   = seq;
    h.len   = len;
    lip_pack_hdr(frame, &h);
    if (len > 0 && payload != NULL) {
        memcpy(frame + LIP_HDR_LEN, payload, len);
    }

    for (uint8_t attempt = 0; attempt <= LIP_MAX_RETRIES; attempt++) {
        if (attempt > 0) {
            h.flags = (uint8_t)(LIP_FLAG_ACK_REQ | LIP_FLAG_RETRANS);
            lip_pack_hdr(frame, &h);
        }
        Udp.beginPacket(g_ine_ip, g_ine_port);
        Udp.write(frame, (size_t)(LIP_HDR_LEN + len));
        Udp.endPacket();

        uint32_t t0 = ZsutMillis();
        while ((uint32_t)(ZsutMillis() - t0) < LIP_ACK_TIMEOUT_MS) {
            int16_t ack_seq = -1;
            if (poll_one_udp(&ack_seq) == 1 && ack_seq == (int16_t)seq) {
                return 0;
            }
            ZsutEthernet.maintain();
        }
    }

    return -1;
}

int lip_avr_init(uint16_t local_port, const uint8_t ine_ip[4], uint16_t ine_port) {
    uint8_t mac[6] = {
        0x00, 0xAA, 0xBB, 0xCC,
        (uint8_t)((local_port >> 8) & 0xFFU),
        (uint8_t)(local_port & 0xFFU)
    };
    ZsutEthernet.begin(mac);
    Udp.begin(local_port);

    g_ine_ip = ZsutIPAddress(ine_ip[0], ine_ip[1], ine_ip[2], ine_ip[3]);
    g_ine_port = ine_port;
    g_tx_seq = 0;
    g_has_rx = 0;
    g_has_cfg = 0;
    g_rx_head = g_rx_tail = g_rx_count = 0;
    return 0;
}

int lip_avr_register(uint8_t role, uint8_t *out_w, uint8_t *out_h, uint8_t *out_alp_addr) {
    uint8_t reg_pay[1] = { role };

    /* Ponawiamy rejestracje az INE bedzie gotowe i potwierdzi ACK */
    while (lip_send_reliable(LIP_TYPE_REG, LIP_PORT_NONE, reg_pay, 1) != 0) {
        ZsutEthernet.maintain();
    }

    /* Czekamy na pakiet LIP_CONFIG po rejestracji wszystkich wezlow */
    while (!g_has_cfg) {
        poll_one_udp(NULL);
        ZsutEthernet.maintain();
    }

    if (out_w)        *out_w        = g_cfg_bytes[0];
    if (out_h)        *out_h        = g_cfg_bytes[1];
    if (out_alp_addr) *out_alp_addr = g_cfg_bytes[2];
    return 0;
}

int lip_avr_send_data(uint8_t port, const uint8_t *alp_pkt, uint8_t len) {
    return lip_send_reliable(LIP_TYPE_DATA, port, alp_pkt, len);
}

int lip_avr_send_log(const char *msg) {
    size_t len = strlen(msg);
    if (len > LIP_MAX_PAYLOAD) {
        len = LIP_MAX_PAYLOAD;
    }
    return lip_send_reliable(LIP_TYPE_LOG, LIP_PORT_NONE, (const uint8_t *)msg, (uint8_t)len);
}

uint8_t lip_avr_recv_data(uint8_t *out_port, uint8_t *out_buf, uint8_t max_len) {
    poll_one_udp(NULL);
    return rx_pop(out_port, out_buf, max_len);
}

void lip_avr_maintain(void) {
    ZsutEthernet.maintain();
}
