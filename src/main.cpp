#include <Arduino.h>
#include <iic_manager.h>
#include <lcd_encoder_manager.h>
#include <wifi_manager.h>
#include <thingsboard_manager.h>

void setup() {
    Serial.begin(115200);
    lcd_encoder_init();
    iic_init();
    wifi_init();
    tb_init();
}

void loop() {
    if (iic_update()) {
        encoder_requestRedraw();
        tb_notifyModulesChanged();
    }
    tb_update();
    encoder_update();
}