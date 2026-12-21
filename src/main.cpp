#include <Arduino.h>
#include <iic_manager.h>
#include <lcd_encoder_manager.h>
#include <wifi_manager.h>
#include <thingsboard_manager.h>

#ifdef TESTING_LOG_HEAP
static uint32_t lastLogMs = 0;
constexpr uint32_t LOG_INTERVAL_MS = 5UL * 1000UL; // 5 seconds

void logHeap(const char *tag) {
    Serial.printf("[HEAP] %-14s free=%lu min=%lu maxBlock=%lu stackMin=%u\n", tag,
                  ESP.getFreeHeap(), ESP.getMinFreeHeap(),
                  ESP.getMaxAllocHeap(),
                  uxTaskGetStackHighWaterMark(NULL));
}
#endif

void setup() {
#ifdef TESTING_LOG_HEAP
    logHeap("[setup]");
#endif
    Serial.begin(115200);
#ifdef TESTING_LOG_HEAP
    logHeap("[serial]");
#endif
    lcd_encoder_init();
#ifdef TESTING_LOG_HEAP
    logHeap("[lcd_encoder_init]");
#endif
    iic_init();
#ifdef TESTING_LOG_HEAP
    logHeap("[iic_init]");
#endif
    wifi_init();
#ifdef TESTING_LOG_HEAP
    logHeap("[wifi_init]");
#endif
    tb_init();
#ifdef TESTING_LOG_HEAP
    logHeap("[tb_init]");
#endif
}

void loop() {
    if (iic_update()) {
        encoder_requestRedraw();
        tb_notifyModulesChanged();
    }
    tb_update();
    encoder_update();

#ifdef TESTING_LOG_HEAP
    if (millis() >= lastLogMs + LOG_INTERVAL_MS) {
        lastLogMs = millis();
        logHeap("[loop]");
        for (uint8_t d = 0; d < iic_getDrawerCount(); d++)
            Serial.printf("drawer %u addr=0x%02X tinies=%u\n", d, iic_getDrawerAddr(d), iic_getTinyCount(d));
    }
#endif
}
