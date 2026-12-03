#include <Arduino.h>
#include <iic_manager.h>
#include <lcd_encoder_manager.h>

void setup() {
    Serial.begin(115200);
    lcd_encoder_init();
    iic_init();
}

void loop() {
    if (iic_update())
        encoder_requestRedraw();
    encoder_update();
}