#include "alp_avr.h"
#include "lip_avr.h"

#include <stdio.h>
#include <string.h>

static uint8_t g_w = 0;
static uint8_t g_h = 0;
static uint8_t g_my_addr = 0;

int alp_avr_init(uint16_t local_port, const uint8_t ine_ip[4], uint16_t ine_port) {
    if (lip_avr_init(local_port, ine_ip, ine_port) != 0) {
        return -1;
    }
    return lip_avr_register(LIP_ROLE_CPU, &g_w, &g_h, &g_my_addr);
}

uint8_t alp_avr_my_addr(void) {
    return g_my_addr;
}

uint8_t alp_avr_mesh_w(void) {
    return g_w;
}

uint8_t alp_avr_mesh_h(void) {
    return g_h;
}

int alp_avr_send(uint8_t dst_addr, uint8_t msg_type, const uint8_t *payload, uint8_t len) {
    if (len > ALP_MAX_PAYLOAD) {
        return -1;
    }

    uint8_t pkt[ALP_MAX_PACKET];
    alp_hdr_t h;
    h.src  = g_my_addr;
    h.dst  = dst_addr;
    h.type = msg_type;
    h.ttl  = ALP_DEFAULT_TTL;
    h.len  = len;
    alp_pack_hdr(pkt, &h);
    if (len > 0 && payload != NULL) {
        memcpy(pkt + ALP_HDR_LEN, payload, len);
    }

    uint8_t out_port = alp_route_next_port(g_my_addr, dst_addr);
    if (out_port == LIP_PORT_NONE) {
        return -1;
    }
    return lip_avr_send_data(out_port, pkt, (uint8_t)(ALP_HDR_LEN + len));
}

int alp_avr_poll(alp_hdr_t *out_hdr, uint8_t *out_payload, uint8_t max_len) {
    uint8_t pkt[ALP_MAX_PACKET];
    uint8_t in_port = 0;
    uint8_t n = lip_avr_recv_data(&in_port, pkt, sizeof(pkt));
    if (n < ALP_HDR_LEN) {
        return 0;
    }

    alp_hdr_t h;
    if (alp_unpack_hdr(pkt, &h) != 0) {
        return 0;
    }
    if (n < (uint8_t)(ALP_HDR_LEN + h.len)) {
        return 0;
    }

    uint8_t next_port = alp_route_next_port(g_my_addr, h.dst);
    if (next_port == LIP_PORT_NONE) {
        /* Pakiet przeznaczony dla tego wezla CPU -> przekazujemy do aplikacji */
        if (out_hdr) {
            *out_hdr = h;
        }
        uint8_t copy_len = (h.len <= max_len) ? h.len : max_len;
        if (copy_len > 0 && out_payload != NULL) {
            memcpy(out_payload, pkt + ALP_HDR_LEN, copy_len);
        }
        return 1;
    }

    /* Pakiet tranzytowy -> routing XY hop-by-hop */
    if (h.ttl <= 1U) {
        lip_avr_send_log("DROP TTL=0");
        return 0;
    }
    h.ttl--;
    alp_pack_hdr(pkt, &h);

    char msg[48];
    snprintf(msg, sizeof(msg), "FWD %s 0x%02X->0x%02X p%u->p%u",
             alp_msg_name(h.type), h.src, h.dst, in_port, next_port);
    lip_avr_send_log(msg);
    lip_avr_send_data(next_port, pkt, (uint8_t)(ALP_HDR_LEN + h.len));
    return 0;
}

void alp_avr_log(const char *msg) {
    lip_avr_send_log(msg);
}

void alp_avr_tick(void) {
    lip_avr_maintain();
}
