#include <Arduino.h>
#include <iic_manager.h>
#include <lcd_encoder_manager.h>
#include <wifi_manager.h>
#include <thingsboard_manager.h>

// static uint32_t lastLogMs = 0;
// constexpr uint32_t LOG_INTERVAL_MS = 5UL * 1000UL; // 5 seconds

// void logHeap(const char *tag) {
//     Serial.printf("[HEAP] %-14s free=%lu min=%lu maxBlock=%lu stackMin=%u\n", tag,
//                   ESP.getFreeHeap(), ESP.getMinFreeHeap(),
//                   ESP.getMaxAllocHeap(),
//                   uxTaskGetStackHighWaterMark(NULL));
// }

void setup() {
    logHeap("[setup]");
    Serial.begin(115200);
    logHeap("[serial]");
    lcd_encoder_init();
    logHeap("[lcd_encoder_init]");
    iic_init();
    logHeap("[iic_init]");
    wifi_init();
    logHeap("[wifi_init]");
    tb_init();
    logHeap("[tb_init]");
}

void loop() {
    if (iic_update()) {
        encoder_requestRedraw();
        tb_notifyModulesChanged();
    }
    tb_update();
    encoder_update();

    // if (millis() >= lastLogMs + LOG_INTERVAL_MS) {
    //     lastLogMs = millis();
    //     logHeap("[loop]");
    //     for (uint8_t d = 0; d < iic_getDrawerCount(); d++)
    //         Serial.printf("drawer %u addr=0x%02X tinies=%u\n", d, iic_getDrawerAddr(d), iic_getTinyCount(d));
    // }
}
