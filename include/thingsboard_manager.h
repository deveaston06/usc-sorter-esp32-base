#ifndef THINGSBOARD_MANAGER_H
#define THINGSBOARD_MANAGER_H

#include <Arduino.h>
#include <WiFi.h>
#include <Arduino_MQTT_Client.h>
#include <Server_Side_RPC.h>
#include <ThingsBoard.h>
#include <iic_manager.h>
#include <wifi_manager.h>
#include <credentials.h>

void tb_init();
void tb_update();
void tb_notifyModulesChanged();
bool tb_isConnected();

#endif