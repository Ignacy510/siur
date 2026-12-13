#ifndef LIP_AVR_H
#define LIP_AVR_H

#include <stdint.h>
#include "proto_lip.h"

/* Inicjalizuje karte Ethernet/UDP w emulatorze na wskazanym porcie lokalnym */
int lip_avr_init(uint16_t local_port, const uint8_t ine_ip[4], uint16_t ine_port);

/* Rejestruje wezel w INE i odbiera konfiguracje (W, H, adres ALP) */
int lip_avr_register(uint8_t role, uint8_t *out_w, uint8_t *out_h, uint8_t *out_alp_addr);

/* Wysyla niezawodnie ramke LIP_DATA z pakietem ALP przez port lokalny */
int lip_avr_send_data(uint8_t port, const uint8_t *alp_pkt, uint8_t len);

/* Wysyla krotki komunikat diagnostyczny do wyswietlenia w INE */
int lip_avr_send_log(const char *msg);

/* Nieblokujacy odbior ramki LIP_DATA. Zwraca dlugosc danych (>0) lub 0 gdy brak. */
uint8_t lip_avr_recv_data(uint8_t *out_port, uint8_t *out_buf, uint8_t max_len);

/* Okresowa obsluga warstwy Ethernet (wywolywac w loop()) */
void lip_avr_maintain(void);

#endif /* LIP_AVR_H */
