#ifndef VQ_APP_H
#define VQ_APP_H

#include <stdint.h>
#include "proto_alp.h"

/* Inicjalizuje stan aplikacji 2D Vector Quantization */
void vq_app_init(void);

/* Obsluguje pakiet ALP dostarczony przez warstwe ALP do tego wezla CPU */
void vq_app_handle(const alp_hdr_t *hdr, const uint8_t *payload);

#endif /* VQ_APP_H */
