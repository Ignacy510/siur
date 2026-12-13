#ifndef LIP_LINUX_H
#define LIP_LINUX_H

#include <stdint.h>
#include "proto_lip.h"

/* Inicjalizuje gniazdo UDP warstwy LIP po stronie Linuksa (I/O node) */
int lip_init(const char *ine_ip, uint16_t ine_port, uint16_t local_port);

/* Rejestruje wezel w INE i odbiera konfiguracje (rozmiar siatki i adres ALP) */
int lip_register(uint8_t role, uint8_t *out_w, uint8_t *out_h, uint8_t *out_alp_addr);

/* Wysyla niezawodnie pakiet danych (ALP) przez wskazany port lokalny */
int lip_send_data(uint8_t port, const uint8_t *alp_pkt, uint8_t len);

/* Odbiera pakiet ALP (z bufora lub z sieci) z limitem czasu timeout_ms (> 0).
 * Zwraca dlugosc danych (>0), 0 przy przekroczeniu czasu lub -1 przy bledzie. */
int lip_recv_data(uint8_t *out_buf, uint8_t max_len, int timeout_ms);

#endif /* LIP_LINUX_H */
