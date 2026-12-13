#include <Arduino.h>
#include <stdio.h>

#include "node_config.h"
#include "alp_avr.h"
#include "vq_app.h"

void setup() {
    Serial.begin(115200);
    Serial.print(F("CPU node start port="));
    Serial.println(CPU_UDP_PORT);

    const uint8_t ine_ip[4] = { INE_IP_A, INE_IP_B, INE_IP_C, INE_IP_D };
    alp_avr_init((uint16_t)CPU_UDP_PORT, ine_ip, (uint16_t)INE_UDP_PORT);
    vq_app_init();

    uint8_t a = alp_avr_my_addr();
    char msg[40];
    snprintf(msg, sizeof(msg), "CPU(%u,%u) [0x%02X] port=%u READY",
             ALP_ADDR_X(a), ALP_ADDR_Y(a), a, (unsigned int)CPU_UDP_PORT);
    Serial.println(msg);
    alp_avr_log(msg);
}

void loop() {
    alp_hdr_t hdr;
    uint8_t payload[ALP_MAX_PAYLOAD];

    if (alp_avr_poll(&hdr, payload, sizeof(payload)) > 0) {
        vq_app_handle(&hdr, payload);
    }
    alp_avr_tick();
}
