#ifndef ALP_LINUX_H
#define ALP_LINUX_H

#include <stdint.h>
#include "proto_alp.h"

/* Inicjalizuje warstwe ALP (oraz LIP) dla wezla I/O */
int alp_io_init(const char *ine_ip, uint16_t ine_port, uint16_t local_port,
                uint8_t *out_w, uint8_t *out_h);

/* Zamyka warstwe ALP/LIP */
void alp_io_close(void);

/* Wysyla pakiet ALP pod adres docelowy dst_addr korzystajac z routingu 2D mesh */
int alp_send(uint8_t dst_addr, uint8_t msg_type, const uint8_t *payload, uint8_t len);

/* Odbiera pakiet ALP przeznaczony dla tego wezla.
 * Zwraca dlugosc payloadu (>=0), -2 przy timeout, -1 przy bledzie. */
int alp_recv(alp_hdr_t *out_hdr, uint8_t *out_payload, uint8_t max_len, int timeout_ms);

/* Wysyla komunikat diagnostyczny do INE przez warstwe LIP */
int alp_log(const char *text);

#endif /* ALP_LINUX_H */
