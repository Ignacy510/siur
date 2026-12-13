#include "vq_app.h"
#include "alp_avr.h"

#include <Arduino.h>
#include <stdio.h>

static int16_t  g_cb_x[ALP_VQ_MAX_LOCAL_VECTORS];
static int16_t  g_cb_y[ALP_VQ_MAX_LOCAL_VECTORS];
static uint16_t g_start_idx = 0;
static uint16_t g_local_count = 0;

void vq_app_handle(const alp_hdr_t *hdr, const uint8_t *payload) {
    char logbuf[60];

    switch (hdr->type) {
        case ALP_MSG_PING: {
            uint16_t seq = (hdr->len >= 2) ? get_u16_be(payload) : 0;
            snprintf(logbuf, sizeof(logbuf), "RX PING seq=%u od 0x%02X -> TX PONG",
                     seq, hdr->src);
            Serial.println(logbuf);
            alp_avr_log(logbuf);
            alp_avr_send(hdr->src, ALP_MSG_PONG, payload, hdr->len);
            break;
        }

        case ALP_MSG_VQ_DATA: {
            if (hdr->len < 3) {
                break;
            }
            uint16_t start = get_u16_be(payload);
            uint8_t count  = payload[2];
            if (count <= ALP_VQ_MAX_LOCAL_VECTORS && hdr->len >= (uint8_t)(3U + count * 4U)) {
                g_start_idx = start;
                g_local_count = count;
                for (uint8_t i = 0; i < count; i++) {
                    g_cb_x[i] = get_i16_be(payload + 3 + i * 4);
                    g_cb_y[i] = get_i16_be(payload + 3 + i * 4 + 2);
                }
            }
            alp_avr_send(hdr->src, ALP_MSG_VQ_ACK, NULL, 0);
            break;
        }

        case ALP_MSG_VQ_QUERY: {
            if (hdr->len < 4) {
                break;
            }
            int16_t qx = get_i16_be(payload + 0);
            int16_t qy = get_i16_be(payload + 2);

            uint16_t best_idx  = ALP_VQ_NO_IDX;
            uint32_t best_dist = ALP_VQ_NO_DIST;

            /* Obliczenia wylacznie na liczbach calkowitych: d^2 = dx^2 + dy^2 */
            for (uint16_t i = 0; i < g_local_count; i++) {
                int32_t dx = (int32_t)g_cb_x[i] - (int32_t)qx;
                int32_t dy = (int32_t)g_cb_y[i] - (int32_t)qy;
                uint32_t d2 = (uint32_t)(dx * dx + dy * dy);
                if (i == 0 || d2 < best_dist) {
                    best_dist = d2;
                    best_idx = (uint16_t)(g_start_idx + i);
                }
            }

            uint8_t res[6];
            put_u16_be(res + 0, best_idx);
            put_u32_be(res + 2, best_dist);
            alp_avr_send(hdr->src, ALP_MSG_VQ_RESULT, res, 6);
            break;
        }

        default:
            break;
    }
}
