#ifndef PROTO_ALP_H
#define PROTO_ALP_H

#include <stdint.h>
#include "proto_lip.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Protokol ALP (Application Layer Protocol) - adresacja i routing w 2D mesh.
 * Format naglowka (4 bajty, Big-Endian):
 *
 *  0                   1                   2                   3
 *  0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
 * +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 * |    SrcAddr    |    DstAddr    |MsgType|  TTL  |  PayloadLen   |
 * +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 *
 * Adresacja ALP (1 bajt):
 *   - wezel CPU (x, y): ((x & 0x0F) << 4) | (y & 0x0F), gdzie 0 <= x,y <= 13
 *   - wezel I/O: 0xFF (podlaczony do portu 4 wezla CPU (0,0))
 */

#define ALP_ADDR_IO              0xFFU
#define ALP_MAKE_ADDR(x, y)      ((uint8_t)((((uint8_t)(x) & 0x0FU) << 4) | ((uint8_t)(y) & 0x0FU)))
#define ALP_ADDR_X(a)            ((uint8_t)(((a) >> 4) & 0x0FU))
#define ALP_ADDR_Y(a)            ((uint8_t)((a) & 0x0FU))

/* Typy pakietow ALP (4 bity: bity 7..4 bajtu 2) */
#define ALP_MSG_PING             1U  /* Demo 1: I/O -> CPU [seq(u16), text...] */
#define ALP_MSG_PONG             2U  /* Demo 1: CPU -> I/O [seq(u16), text...] */
#define ALP_MSG_VQ_INIT          3U  /* Demo 2: I/O -> CPU [total_N(u16), start_idx(u16), local_count(u16)] */
#define ALP_MSG_VQ_CODEBOOK      4U  /* Demo 2: I/O -> CPU [offset(u16), count(u8), res(u8), (x,y)...] */
#define ALP_MSG_VQ_QUERY         5U  /* Demo 2: I/O -> CPU [query_id(u16), qx(i16), qy(i16)] */
#define ALP_MSG_VQ_RESULT        6U  /* Demo 2: CPU -> I/O [query_id(u16), best_idx(u16), best_dist_sq(u32)] */
#define ALP_MSG_VQ_ACK           7U  /* Demo 2: CPU -> I/O [ack_type(u8), status(u8)] */

/* Rozmiary pakietu ALP */
#define ALP_HDR_LEN              4U
#define ALP_MAX_PAYLOAD          60U /* LIP_MAX_PAYLOAD (64) - ALP_HDR_LEN (4) */
#define ALP_MAX_PACKET           (ALP_HDR_LEN + ALP_MAX_PAYLOAD)
#define ALP_DEFAULT_TTL          15U

/* Parametry zadania 2D Vector Quantization */
#define ALP_VQ_MAX_LOCAL_VECTORS 32U
#define ALP_VQ_MAX_VEC_PER_PKT   12U /* 4B naglowek + 12 * 4B = 52B <= 60B */
#define ALP_VQ_COORD_MIN         (-16383)
#define ALP_VQ_COORD_MAX         (16383)
#define ALP_VQ_NO_IDX            0xFFFFU
#define ALP_VQ_NO_DIST           0xFFFFFFFFUL

#define ALP_VQ_ACK_INIT          1U
#define ALP_VQ_ACK_CODEBOOK      2U

/* Struktura zdekodowanego naglowka ALP */
typedef struct {
    uint8_t src;
    uint8_t dst;
    uint8_t type;
    uint8_t ttl;
    uint8_t len;
} alp_hdr_t;

static inline void alp_pack_hdr(uint8_t *out, const alp_hdr_t *h) {
    out[0] = h->src;
    out[1] = h->dst;
    out[2] = (uint8_t)(((h->type & 0x0FU) << 4) | (h->ttl & 0x0FU));
    out[3] = h->len;
}

static inline int alp_unpack_hdr(const uint8_t *in, alp_hdr_t *h) {
    h->src  = in[0];
    h->dst  = in[1];
    h->type = (uint8_t)((in[2] >> 4) & 0x0FU);
    h->ttl  = (uint8_t)(in[2] & 0x0FU);
    h->len  = in[3];
    if (h->len > ALP_MAX_PAYLOAD) {
        return -1;
    }
    return 0;
}

/*
 * Algorytm routingu XY dla siatki 2D mesh.
 * Zwraca numer portu wyjsciowego LIP (0..4) lub LIP_PORT_NONE,
 * gdy pakiet osiagnal wezel docelowy.
 *
 * Zasada:
 *   1. Jesli nadawca to I/O (0xFF), zawsze wysylaj portem 0 (do CPU(0,0)).
 *   2. Jesli cel to I/O (0xFF):
 *      - na CPU(0,0) wyslij portem 4 (LIP_PORT_IO),
 *      - w przeciwnym razie kieruj do (0,0) najpierw po X (W=3), potem po Y (N=0).
 *   3. Jesli cel to CPU(dx, dy):
 *      - porownaj dx z mx: dx > mx -> E(1), dx < mx -> W(3),
 *      - gdy dx == mx, porownaj dy z my: dy > my -> S(2), dy < my -> N(0),
 *      - gdy dx == mx oraz dy == my -> LIP_PORT_NONE (dostarczenie lokalne).
 */
static inline uint8_t alp_route_next_port(uint8_t my_addr, uint8_t dst_addr) {
    if (my_addr == dst_addr) {
        return LIP_PORT_NONE;
    }
    if (my_addr == ALP_ADDR_IO) {
        return 0U;
    }

    uint8_t mx = ALP_ADDR_X(my_addr);
    uint8_t my = ALP_ADDR_Y(my_addr);

    if (dst_addr == ALP_ADDR_IO) {
        if (mx == 0U && my == 0U) {
            return LIP_PORT_IO;
        }
        if (mx > 0U) {
            return LIP_PORT_W;
        }
        return LIP_PORT_N;
    }

    uint8_t dx = ALP_ADDR_X(dst_addr);
    uint8_t dy = ALP_ADDR_Y(dst_addr);

    if (dx > mx) {
        return LIP_PORT_E;
    }
    if (dx < mx) {
        return LIP_PORT_W;
    }
    if (dy > my) {
        return LIP_PORT_S;
    }
    if (dy < my) {
        return LIP_PORT_N;
    }
    return LIP_PORT_NONE;
}

static inline const char *alp_msg_name(uint8_t t) {
    switch (t) {
        case ALP_MSG_PING:        return "PING";
        case ALP_MSG_PONG:        return "PONG";
        case ALP_MSG_VQ_INIT:     return "VQ_INIT";
        case ALP_MSG_VQ_CODEBOOK: return "VQ_CODEBOOK";
        case ALP_MSG_VQ_QUERY:    return "VQ_QUERY";
        case ALP_MSG_VQ_RESULT:   return "VQ_RESULT";
        case ALP_MSG_VQ_ACK:      return "VQ_ACK";
        default:                  return "UNK";
    }
}

#ifdef __cplusplus
}
#endif

#endif /* PROTO_ALP_H */
