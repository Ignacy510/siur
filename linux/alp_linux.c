#include "alp_linux.h"
#include "lip_linux.h"

#include <string.h>

static uint8_t g_my_addr = ALP_ADDR_IO;

int alp_io_init(const char *ine_ip, uint16_t ine_port, uint16_t local_port,
                uint8_t *out_w, uint8_t *out_h) {
    if (lip_init(ine_ip, ine_port, local_port) != 0) {
        return -1;
    }
    if (lip_register(LIP_ROLE_IO, out_w, out_h, &g_my_addr) != 0) {
        lip_close();
        return -1;
    }
    return 0;
}

void alp_io_close(void) {
    lip_close();
}

int alp_send(uint8_t dst_addr, uint8_t msg_type, const uint8_t *payload, uint8_t len) {
    if (len > ALP_MAX_PAYLOAD) {
        return -1;
    }

    uint8_t pkt[ALP_MAX_PACKET];
    alp_hdr_t h = {
        .src = g_my_addr,
        .dst = dst_addr,
        .type = msg_type,
        .ttl = ALP_DEFAULT_TTL,
        .len = len
    };
    alp_pack_hdr(pkt, &h);
    if (len > 0 && payload != NULL) {
        memcpy(pkt + ALP_HDR_LEN, payload, len);
    }

    uint8_t port = alp_route_next_port(g_my_addr, dst_addr);
    if (port == LIP_PORT_NONE) {
        return -1;
    }
    return lip_send_data(port, pkt, (uint8_t)(ALP_HDR_LEN + len));
}

int alp_recv(alp_hdr_t *out_hdr, uint8_t *out_payload, uint8_t max_len, int timeout_ms) {
    uint8_t pkt[ALP_MAX_PACKET];
    uint8_t in_port = 0;

    int n = lip_recv_data(&in_port, pkt, sizeof(pkt), timeout_ms);
    if (n == 0) {
        return -2; /* timeout */
    }
    if (n < (int)ALP_HDR_LEN) {
        return -1;
    }

    alp_hdr_t h;
    if (alp_unpack_hdr(pkt, &h) != 0) {
        return -1;
    }
    if (n < (int)(ALP_HDR_LEN + h.len)) {
        return -1;
    }

    if (out_hdr) {
        *out_hdr = h;
    }
    uint8_t copy_len = (h.len <= max_len) ? h.len : max_len;
    if (copy_len > 0 && out_payload != NULL) {
        memcpy(out_payload, pkt + ALP_HDR_LEN, copy_len);
    }
    return (int)copy_len;
}

int alp_log(const char *text) {
    return lip_send_log(text);
}
