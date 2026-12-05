#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiProv.h>

void wifi_init(bool forceReprovision = false);
bool wifi_isConnected();
bool wifi_isProvisioning();
const char *wifi_getServiceName();

#endif