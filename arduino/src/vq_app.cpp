#include "vq_app.h"
#include "alp_avr.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

static int16_t  g_cb_x[ALP_VQ_MAX_LOCAL_VECTORS];
static int16_t  g_cb_y[ALP_VQ_MAX_LOCAL_VECTORS];
static uint16_t g_total_n = 0;
static uint16_t g_start_idx = 0;
static uint16_t g_local_count = 0;

void vq_app_init(void) {
    g_total_n = 0;
    g_start_idx = 0;
    g_local_count = 0;
}

static void send_vq_ack(uint8_t dst, uint8_t ack_type, uint8_t status) {
    uint8_t ack[2] = { ack_type, status };
    alp_avr_send(dst, ALP_MSG_VQ_ACK, ack, 2);
}

void vq_app_handle(const alp_hdr_t *hdr, const uint8_t *payload) {
    char logbuf[60];

    switch (hdr->type) {
        case ALP_MSG_PING: {
            uint16_t seq = (hdr->len >= 2) ? get_u16_be(payload) : 0;
            snprintf(logbuf, sizeof(logbuf), "RX PING from 0x%02X seq=%u -> TX PONG",
                     hdr->src, seq);
            Serial.println(logbuf);
            alp_avr_log(logbuf);
            alp_avr_send(hdr->src, ALP_MSG_PONG, payload, hdr->len);
            break;
        }

        case ALP_MSG_VQ_INIT: {
            if (hdr->len < 6) {
                send_vq_ack(hdr->src, ALP_VQ_ACK_INIT, 1);
                break;
            }
            g_total_n     = get_u16_be(payload + 0);
            g_start_idx   = get_u16_be(payload + 2);
            uint16_t lcnt = get_u16_be(payload + 4);
            if (lcnt > ALP_VQ_MAX_LOCAL_VECTORS) {
                g_local_count = 0;
                send_vq_ack(hdr->src, ALP_VQ_ACK_INIT, 1);
                break;
            }
            g_local_count = lcnt;
            snprintf(logbuf, sizeof(logbuf), "VQ_INIT N=%u start=%u cnt=%u",
                     g_total_n, g_start_idx, g_local_count);
            alp_avr_log(logbuf);
            send_vq_ack(hdr->src, ALP_VQ_ACK_INIT, 0);
            break;
        }

        case ALP_MSG_VQ_CODEBOOK: {
            if (hdr->len < 4) {
                send_vq_ack(hdr->src, ALP_VQ_ACK_CODEBOOK, 1);
                break;
            }
            uint16_t offset = get_u16_be(payload + 0);
            uint8_t count   = payload[2];
            if ((uint16_t)offset + count > g_local_count ||
                hdr->len < (uint8_t)(4 + count * 4)) {
                send_vq_ack(hdr->src, ALP_VQ_ACK_CODEBOOK, 1);
                break;
            }
            for (uint8_t i = 0; i < count; i++) {
                g_cb_x[offset + i] = get_i16_be(payload + 4 + i * 4);
                g_cb_y[offset + i] = get_i16_be(payload + 4 + i * 4 + 2);
            }
            send_vq_ack(hdr->src, ALP_VQ_ACK_CODEBOOK, 0);
            break;
        }

        case ALP_MSG_VQ_QUERY: {
            if (hdr->len < 6) {
                break;
            }
            uint16_t qid = get_u16_be(payload + 0);
            int16_t qx   = get_i16_be(payload + 2);
            int16_t qy   = get_i16_be(payload + 4);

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

            snprintf(logbuf, sizeof(logbuf), "VQ qid=%u best=%u d2=%lu",
                     qid, best_idx, (unsigned long)best_dist);
            alp_avr_log(logbuf);

            uint8_t res[8];
            put_u16_be(res + 0, qid);
            put_u16_be(res + 2, best_idx);
            put_u32_be(res + 4, best_dist);
            alp_avr_send(hdr->src, ALP_MSG_VQ_RESULT, res, 8);
            break;
        }

        default:
            break;
    }
}
