#ifndef PROTO_LIP_H
#define PROTO_LIP_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Protokol LIP (Link Protocol) - warstwa lacza nad UDP.
 * Format naglowka (3 bajty, Big-Endian / network byte order):
 *
 *  0                   1                   2
 *  0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3
 * +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 * |  Type |  Port |      Seq      |  PayloadLen   |
 * +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
 *
 * Kazda ramka inna niz ACK (REG, CONFIG, DATA, LOG) jest potwierdzana przez LIP_TYPE_ACK.
 */

/* Typy ramek LIP (4 bity: bity 7..4 bajtu 0) */
#define LIP_TYPE_REG       1U  /* Rejestracja wezla w INE: payload [role(1B)] */
#define LIP_TYPE_CONFIG    2U  /* Konfiguracja z INE: payload [W(1B), H(1B), alp_addr(1B)] */
#define LIP_TYPE_DATA      3U  /* Przesyl pakietu ALP: payload [pakiet ALP] */
#define LIP_TYPE_LOG       4U  /* Komunikat diagnostyczny ASCII do wyswietlenia w INE */
#define LIP_TYPE_ACK       5U  /* Potwierdzenie odbioru ramki o numerze Seq (payload 0 B) */

/* Numery portow lokalnych wezla w topologii 2D mesh (4 bity: bity 3..0 bajtu 0) */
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
#define LIP_HDR_LEN        3U
#define LIP_MAX_PAYLOAD    64U
#define LIP_MAX_FRAME      (LIP_HDR_LEN + LIP_MAX_PAYLOAD)

/* Struktura zdekodowanego naglowka LIP */
typedef struct {
    uint8_t type;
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

/* Serializuje naglowek LIP do 3-bajtowego bufora */
static inline void lip_pack_hdr(uint8_t *out, const lip_hdr_t *h) {
    out[0] = (uint8_t)(((h->type & 0x0FU) << 4) | (h->port & 0x0FU));
    out[1] = h->seq;
    out[2] = h->len;
}

/* Deserializuje 3-bajtowy naglowek LIP; zwraca 0 gdy poprawny, -1 w p.p. */
static inline int lip_unpack_hdr(const uint8_t *in, lip_hdr_t *h) {
    h->type = (uint8_t)((in[0] >> 4) & 0x0FU);
    h->port = (uint8_t)(in[0] & 0x0FU);
    h->seq  = in[1];
    h->len  = in[2];
    if (h->type < LIP_TYPE_REG || h->type > LIP_TYPE_ACK || h->len > LIP_MAX_PAYLOAD) {
        return -1;
    }
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* PROTO_LIP_H */
