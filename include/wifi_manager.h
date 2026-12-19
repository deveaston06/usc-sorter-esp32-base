#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiProv.h>
#include <Preferences.h>
#define WIFI_NVS_NS "wifi_cfg"
#define WIFI_FORCE_KEY "force_prov"

void wifi_init(bool forceReprovision = false);
void wifi_requestReprovision();
const char *wifi_getPop();
bool wifi_isConnected();
bool wifi_isProvisioning();
const char *wifi_getServiceName();

#endif