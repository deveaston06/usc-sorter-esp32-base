#ifndef THINGSBOARD_MANAGER_H
#define THINGSBOARD_MANAGER_H

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <Preferences.h>
#include <Provision.h>
#include <Arduino_MQTT_Client.h>
#include <Server_Side_RPC.h>
#include <Attribute_Request.h>
#include <Shared_Attribute_Update.h>
#include <ThingsBoard.h>
#include <iic_manager.h>
#include <wifi_manager.h>
#include <credentials.h>
#include <session_manager.h>

constexpr uint32_t PROVISION_TIMEOUT_MS = 10000;

enum ClaimState : uint8_t { CLAIM_IDLE, CLAIM_ACTIVE, CLAIM_EXPIRED };

void tb_init();
void tb_update();
void tb_notifyModulesChanged();
bool tb_isConnected();

bool tb_isProvisioned();
const char *tb_getDeviceName();

bool tb_isClaimed();
const char *tb_getOwnerEmail();
ClaimState tb_getClaimState();
const char *tb_getClaimSecret();
uint32_t tb_getClaimRetrySeconds();
bool tb_startClaim();

const char *tb_getItemForUdid(const uint8_t *udid); // nullptr if not linked

// Device initiated RPC: associated / picked / placed. count may be 0 (empty list).
// stockEntry is only sent for picked / placed.
bool tb_sendResult(const char *method, const char *const *itemCodes,
                   const char *const *targets, uint8_t count,
                   const char *stockEntry = nullptr);

#endif