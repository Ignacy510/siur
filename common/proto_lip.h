#ifndef PROTO_LIP_H
#define PROTO_LIP_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Protokol LIP (Link Protocol) - warstwa lacza nad UDP.
 * Format naglowka (4 bajty, Big-Endian / network byte order):
 *
 *  0                   1                   2                   3
 *  0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
 * +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 * |Ver|  Type |Flg|  Port |  Res  |      Seq      |  PayloadLen   |
 * +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 */

#define LIP_VERSION        1U

/* Typy ramek LIP (4 bity: bity 5..2 bajtu 0) */
#define LIP_TYPE_REG       1U  /* Rejestracja wezla w INE: payload [role(1B)] */
#define LIP_TYPE_CONFIG    2U  /* Konfiguracja z INE: payload [W(1B), H(1B), alp_addr(1B)] */
#define LIP_TYPE_DATA      3U  /* Przesyl pakietu ALP: payload [pakiet ALP] */
#define LIP_TYPE_LOG       4U  /* Komunikat diagnostyczny ASCII do wyswietlenia w INE */
#define LIP_TYPE_ACK       5U  /* Potwierdzenie odbioru ramki o numerze Seq (payload 0 B) */

/* Flagi LIP (2 bity: bity 1..0 bajtu 0) */
#define LIP_FLAG_ACK_REQ   0x01U  /* Nadawca wymaga odeslania LIP_ACK */
#define LIP_FLAG_RETRANS   0x02U  /* Ramka jest retransmisja */

/* Numery portow lokalnych wezla w topologii 2D mesh (4 bity: bity 7..4 bajtu 1) */
#define LIP_PORT_N         0U     /* Polnoc: (x, y - 1) */
#define LIP_PORT_E         1U     /* Wschod: (x + 1, y) */
#define LIP_PORT_S         2U     /* Poludnie: (x, y + 1) */
#define LIP_PORT_W         3U     /* Zachod: (x - 1, y) */
#define LIP_PORT_IO        4U     /* Port dodatkowy na CPU(0,0) do I/O node */
#define LIP_PORT_NONE      0x0FU  /* Brak portu (ramki sterujace / dostarczenie lokalne) */

/* Role wezlow przy rejestracji (LIP_TYPE_REG) */
#define LIP_ROLE_CPU       0U
#define LIP_ROLE_IO        1U

/* Rozmiary ramki LIP */
#define LIP_HDR_LEN        4U
#define LIP_MAX_PAYLOAD    64U
#define LIP_MAX_FRAME      (LIP_HDR_LEN + LIP_MAX_PAYLOAD)

/* Struktura zdekodowanego naglowka LIP */
typedef struct {
    uint8_t ver;
    uint8_t type;
    uint8_t flags;
    uint8_t port;
    uint8_t seq;
    uint8_t len;
} lip_hdr_t;

/* --- Funkcje pomocnicze Big-Endian (niezalezne od architektury AVR/x86_64) --- */

static inline void put_u16_be(uint8_t *b, uint16_t v) {
    b[0] = (uint8_t)((v >> 8) & 0xFFU);
    b[1] = (uint8_t)(v & 0xFFU);
}

static inline uint16_t get_u16_be(const uint8_t *b) {
    return (uint16_t)(((uint16_t)b[0] << 8) | (uint16_t)b[1]);
}

static inline void put_i16_be(uint8_t *b, int16_t v) {
    put_u16_be(b, (uint16_t)v);
}

static inline int16_t get_i16_be(const uint8_t *b) {
    return (int16_t)get_u16_be(b);
}

static inline void put_u32_be(uint8_t *b, uint32_t v) {
    b[0] = (uint8_t)((v >> 24) & 0xFFU);
    b[1] = (uint8_t)((v >> 16) & 0xFFU);
    b[2] = (uint8_t)((v >> 8) & 0xFFU);
    b[3] = (uint8_t)(v & 0xFFU);
}

static inline uint32_t get_u32_be(const uint8_t *b) {
    return ((uint32_t)b[0] << 24) |
           ((uint32_t)b[1] << 16) |
           ((uint32_t)b[2] << 8)  |
           ((uint32_t)b[3]);
}

/* Serializuje naglowek LIP do 4-bajtowego bufora */
static inline void lip_pack_hdr(uint8_t *out, const lip_hdr_t *h) {
    out[0] = (uint8_t)(((h->ver & 0x03U) << 6) |
                       ((h->type & 0x0FU) << 2) |
                       (h->flags & 0x03U));
    out[1] = (uint8_t)((h->port & 0x0FU) << 4);
    out[2] = h->seq;
    out[3] = h->len;
}

/* Deserializuje 4-bajtowy naglowek LIP; zwraca 0 gdy poprawny, -1 w p.p. */
static inline int lip_unpack_hdr(const uint8_t *in, lip_hdr_t *h) {
    h->ver   = (uint8_t)((in[0] >> 6) & 0x03U);
    h->type  = (uint8_t)((in[0] >> 2) & 0x0FU);
    h->flags = (uint8_t)(in[0] & 0x03U);
    h->port  = (uint8_t)((in[1] >> 4) & 0x0FU);
    h->seq   = in[2];
    h->len   = in[3];
    if (h->ver != LIP_VERSION || h->len > LIP_MAX_PAYLOAD) {
        return -1;
    }
    return 0;
}

static inline const char *lip_type_name(uint8_t t) {
    switch (t) {
        case LIP_TYPE_REG:    return "REG";
        case LIP_TYPE_CONFIG: return "CONFIG";
        case LIP_TYPE_DATA:   return "DATA";
        case LIP_TYPE_LOG:    return "LOG";
        case LIP_TYPE_ACK:    return "ACK";
        default:              return "UNK";
    }
}

#ifdef __cplusplus
}
#endif

#endif /* PROTO_LIP_H */
