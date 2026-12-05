#include <thingsboard_manager.h>

constexpr char TB_SERVER[] = "eu.thingsboard.cloud";
constexpr uint16_t TB_PORT = 1883U;

constexpr uint16_t MAX_MESSAGE_SIZE = 1024U;
constexpr uint8_t MAX_RPC_SUBSCRIPTIONS = 4U;
constexpr uint8_t MAX_RPC_RESPONSES = 96U; // JSON slots, 89 needed for 8x8 modules
constexpr uint32_t RECONNECT_INTERVAL_MS = 10000;

static WiFiClient wifiClient;
static Arduino_MQTT_Client mqttClient(wifiClient);
static Server_Side_RPC<MAX_RPC_SUBSCRIPTIONS, MAX_RPC_RESPONSES> rpc;
static const std::array<IAPI_Implementation *, 1U> apis = {&rpc};
static ThingsBoard tb(mqttClient, MAX_MESSAGE_SIZE, MAX_MESSAGE_SIZE, Default_Max_Stack_Size, apis);

static bool subscribed = false;
static bool modulesDirty = true;
static uint32_t nextAttemptMs = 0;

static bool tinyExists(uint8_t drawerAddr, uint8_t tinyAddr) {
    for (uint8_t d = 0; d < iic_getDrawerCount(); d++) {
        if (iic_getDrawerAddr(d) != drawerAddr)
        continue;
        for (uint8_t t = 0; t < iic_getTinyCount(d); t++) {
        if (iic_getTinyAddr(d, t) == tinyAddr)
            return true;
        }
    }
    return false;
}

// Params: {"drawer": 16, "tiny": 64, "color": "green"}
static void processSetLed(const JsonVariantConst &data, JsonDocument &response) {
    uint8_t drawer = data["drawer"] | 0;
    uint8_t tiny = data["tiny"] | 0;
    const char *color = data["color"] | "";

    bool ok = false;
    if (tinyExists(drawer, tiny)) {
        if (strcmp(color, "green") == 0)
        ok = iic_sendLedGreen(drawer, tiny);
        else if (strcmp(color, "red") == 0)
        ok = iic_sendLedRed(drawer, tiny);
        else if (strcmp(color, "blue") == 0)
        ok = iic_sendLedBlue(drawer, tiny);
    }
    response["ok"] = ok;
}

// No params, returns {"drawers": [{"addr": 16, "tinies": [64, 65]}]}
static void processGetModules(const JsonVariantConst &data, JsonDocument &response) {
    (void)data;
    JsonArray drawers = response["drawers"].to<JsonArray>();
    for (uint8_t d = 0; d < iic_getDrawerCount(); d++) {
        JsonObject obj = drawers.createNestedObject();
        obj["addr"] = iic_getDrawerAddr(d);
        JsonArray tinies = obj["tinies"].to<JsonArray>();
        for (uint8_t t = 0; t < iic_getTinyCount(d); t++)
        tinies.add(iic_getTinyAddr(d, t));
    }
}

static bool publishModules() {
    uint8_t drawerCount = iic_getDrawerCount();
    uint8_t containerCount = 0;
    for (uint8_t d = 0; d < drawerCount; d++)
        containerCount += iic_getTinyCount(d);

    return tb.sendTelemetryData("drawers", drawerCount) &&
            tb.sendTelemetryData("containers", containerCount);
}

void tb_init() {}

void tb_notifyModulesChanged() { modulesDirty = true; }

bool tb_isConnected() { return tb.connected(); }

void tb_update() {
    if (!wifi_isConnected()) {
        subscribed = false;
        return;
    }

    if (!tb.connected()) {
        subscribed = false;
        if ((int32_t)(millis() - nextAttemptMs) < 0)
        return;
        nextAttemptMs = millis() + RECONNECT_INTERVAL_MS;

        if (!tb.connect(TB_SERVER, TB_TOKEN, TB_PORT)) {
        Serial.println("ThingsBoard connect failed");
        return;
        }
        modulesDirty = true;
    }

    if (!subscribed) {
        static const std::array<RPC_Callback, 2U> callbacks = {
            RPC_Callback{"setLed", processSetLed},
            RPC_Callback{"getModules", processGetModules}};
        if (!rpc.RPC_Subscribe(callbacks.cbegin(), callbacks.cend())) {
        Serial.println("RPC subscribe failed");
        return;
        }
        subscribed = true;
    }

    if (modulesDirty && publishModules())
        modulesDirty = false;

    tb.loop();
}