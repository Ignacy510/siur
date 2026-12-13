#ifndef ALP_AVR_H
#define ALP_AVR_H

#include <stdint.h>
#include "proto_alp.h"

/* Inicjalizuje warstwe ALP + LIP i rejestruje wezel CPU w INE */
int alp_avr_init(uint16_t local_port, const uint8_t ine_ip[4], uint16_t ine_port);

uint8_t alp_avr_my_addr(void);
uint8_t alp_avr_mesh_w(void);
uint8_t alp_avr_mesh_h(void);

/* Wysyla pakiet ALP z tego wezla do dst_addr (z routingiem XY) */
int alp_avr_send(uint8_t dst_addr, uint8_t msg_type, const uint8_t *payload, uint8_t len);

/* Przetwarza jedna ramke z sieci:
 * - pakiety tranzytowe przekazuje dalej (hop-by-hop) i zwraca 0,
 * - pakiet przeznaczony dla tego wezla zwraca do aplikacji (zwraca 1). */
int alp_avr_poll(alp_hdr_t *out_hdr, uint8_t *out_payload, uint8_t max_len);

/* Wysyla komunikat diagnostyczny do INE */
void alp_avr_log(const char *msg);

void alp_avr_tick(void);

#endif /* ALP_AVR_H */
