#include <thingsboard_manager.h>

constexpr char TB_SERVER[] = "eu.thingsboard.cloud";
constexpr uint16_t TB_PORT = 1883U;

constexpr char NVS_NAMESPACE[] = "tb_cfg";
constexpr char NVS_TOKEN_KEY[] = "access_token";
constexpr char NVS_EMAIL_KEY[] = "owner_email";

// Buffers
constexpr uint16_t MAX_RX_SIZE = 4096U; // incoming: association attribute + pick/place lists
constexpr uint16_t MAX_TX_SIZE = 2048U; // outgoing: telemetry + RPC results
constexpr size_t MAX_LINKS = 24U;       // container <-> item links kept in RAM
// Separators ({ [ ,) counted by the library per incoming message:
// each link costs about 3, each pick/place entry about 4, plus headroom.
constexpr size_t MAX_RESPONSE_FIELDS = 96U;
constexpr size_t MAX_ATTRIBUTE_FIELDS = MAX_RESPONSE_FIELDS;
constexpr uint8_t MAX_RPC_SUBSCRIPTIONS = 8U; // 5 methods + headroom
constexpr uint8_t MAX_RPC_RESPONSES = 128U;
constexpr size_t MAX_CONTAINERS_TELEMETRY = 64U;

constexpr uint32_t RECONNECT_INTERVAL_MS = 10000;
constexpr uint32_t ATTR_RETRY_INTERVAL_MS = 10000;
constexpr uint32_t TELEMETRY_INTERVAL_MS = 10UL * 60UL * 1000UL; // 10 minutes
constexpr uint32_t CLAIM_RETRY_MS = 10000UL;
constexpr uint32_t CLAIM_DURATION_MS = 300000UL; // 5 minutes
constexpr char TB_CLAIM_TOPIC[] = "v1/devices/me/claim";

constexpr size_t REQUESTED_ATTRIBUTES = 2U; // "association", "email"
constexpr uint64_t REQUEST_TIMEOUT_MICROSECONDS = 5000U * 1000U;
constexpr std::array<const char *, REQUESTED_ATTRIBUTES> SHARED_ATTRIBUTES_LIST = {"association",
                                                                                   "email"};

static WiFiClient wifiClient;
static Arduino_MQTT_Client mqttClient(wifiClient);
static Preferences prefs;
static Server_Side_RPC<MAX_RPC_SUBSCRIPTIONS, MAX_RPC_RESPONSES> rpc;
static Provision<> prov;
static Attribute_Request<2U, MAX_ATTRIBUTE_FIELDS> attrRequest;
static Shared_Attribute_Update<2U, MAX_ATTRIBUTE_FIELDS> sharedUpdate;
static const std::array<IAPI_Implementation *, 4U> apis = {&rpc, &prov, &attrRequest,
                                                           &sharedUpdate};
static ThingsBoardSized<MAX_RESPONSE_FIELDS> tb(mqttClient, MAX_RX_SIZE, MAX_TX_SIZE,
                                                Default_Max_Stack_Size, apis);

// RPC and shared attribute subscriptions are made once; the library resubscribes them on connect
static bool rpcSubscribed = false;
static bool attrSubscribed = false;
static volatile bool attrRequested = false;
static volatile uint32_t nextAttrRequestMs = 0;

static bool modulesDirty = true;
static uint32_t lastTelemetryMs = 0;
static bool hasPublishedTelemetry = false;
static uint32_t nextAttemptMs = 0;

static char deviceName[24];
static String accessToken;
static volatile bool provisionDone = false;
static volatile bool provisionSuccess = false;
static bool provisionRequestSent = false;
static uint32_t provisionStartMs = 0;

static char claimSecretKey[8];
static ClaimState claimState = CLAIM_IDLE;
static uint32_t claimDeadlineMs = 0;
static uint32_t claimRetryUntilMs = 0;
static uint32_t rpcRequestId = 1;

static char ownerEmail[64];
static bool claimed = false;

struct ModuleLink {
    char udid[UDID_HEX_SIZE];
    char item[ITEM_CODE_LEN];
};
static ModuleLink links[MAX_LINKS];
static uint8_t linkCount = 0;

// ---------------------------------------------------------------------------
// Server-side RPC handlers

static void respondOk(JsonDocument &response, const char *status) {
    response["ok"] = true;
    response["status"] = status;
}

static void respondError(JsonDocument &response, const char *error) {
    response["ok"] = false;
    response["error"] = error;
}

// Accepts a number (16) or a string ("16", "0x10")
static bool parseAddr(JsonVariantConst v, uint8_t &out) {
    long val = -1;
    if (v.is<const char *>()) {
        const char *s = v.as<const char *>();
        if (s == nullptr || s[0] == '\0')
            return false;
        char *end = nullptr;
        val = strtol(s, &end, 0);
        if (end == s || *end != '\0')
            return false;
    } else if (v.is<long>()) {
        val = v.as<long>();
    } else {
        return false;
    }
    if (val < 0 || val > 255)
        return false;
    out = (uint8_t)val;
    return true;
}

// Params: {"targets": ["<tiny udid>", ...]}  (everything is reset to red first, targets go green)
static void processTestLeds(const JsonVariantConst &data, JsonDocument &response) {
    if (session_type() != SESSION_NONE) {
        respondError(response, "busy");
        return;
    }
    JsonArrayConst targets = data["targets"].as<JsonArrayConst>();
    if (targets.isNull()) {
        respondError(response, "bad_params");
        return;
    }

    iic_setAllRed();
    bool allFound = true;
    for (JsonVariantConst v : targets) {
        uint8_t udid[SESSION_UDID_SIZE];
        uint8_t da, ta;
        const char *hex = v | "";
        if (iic_hexToUdid(hex, udid) && iic_findTiny(udid, da, ta))
            iic_sendLedGreen(da, ta);
        else
            allFound = false;
    }

    if (allFound)
        respondOk(response, "completed");
    else
        respondError(response, "container_not_found");
}

// Params: {"drawer_addr": "<drawer address>"}
// Marks every tiny in that drawer as PSA (persistent)
static void processAllTinyPsa(const JsonVariantConst &data, JsonDocument &response) {
    uint8_t addr;
    if (!parseAddr(data["drawer_addr"], addr)) {
        respondError(response, "bad_params");
        return;
    }

    int8_t drawerIdx = -1;
    for (uint8_t d = 0; d < iic_getDrawerCount(); d++) {
        if (iic_getDrawerAddr(d) == addr) {
            drawerIdx = (int8_t)d;
            break;
        }
    }
    if (drawerIdx < 0) {
        respondError(response, "drawer_not_found");
        return;
    }

    uint8_t added = 0;
    bool allOk = true;
    for (uint8_t t = 0; t < iic_getTinyCount(drawerIdx); t++) {
        const uint8_t *udid = iic_getTinyUDID(drawerIdx, t);
        if (!udid || iic_isPSAByUDID(udid))
            continue;
        if (iic_addPSA(drawerIdx, t))
            added++;
        else
            allOk = false;
    }

    response["added"] = added;
    if (allOk)
        respondOk(response, "completed");
    else
        respondError(response, "psa_add_failed");
}

// Params: {"item_code": ["ITEM-001", "ITEM-002"]} ("item_codes" is accepted too)
static void processAssociate(const JsonVariantConst &data, JsonDocument &response) {
    if (session_type() != SESSION_NONE) {
        respondError(response, "busy");
        return;
    }

    JsonArrayConst codes = data["item_code"].as<JsonArrayConst>();
    if (codes.isNull())
        codes = data["item_codes"].as<JsonArrayConst>();
    size_t count = codes.size();
    if (codes.isNull() || count == 0 || count > SESSION_MAX_ITEMS) {
        respondError(response, "bad_params");
        return;
    }
    if (session_unassignedCount() < count) {
        respondError(response, "no_available_container");
        return;
    }

    char items[SESSION_MAX_ITEMS][ITEM_CODE_LEN];
    uint8_t n = 0;
    for (JsonVariantConst v : codes) {
        const char *code = v | "";
        if (code[0] == '\0') {
            respondError(response, "bad_params");
            return;
        }
        snprintf(items[n++], ITEM_CODE_LEN, "%s", code);
    }

    iic_setAllRed();
    session_beginAssociate(items, n);
    respondOk(response, "started");
}

// Shared by pick and place
// Params: {"stock_entry": "MAT-STE-...", "list": [{"item_code": "..", "target": "<udid>", "quantity": 4}]}
static void startListSession(const JsonVariantConst &data, JsonDocument &response,
                             SessionType wanted) {
    if (session_type() != SESSION_NONE) {
        respondError(response, "busy");
        return;
    }

    JsonArrayConst list = data["list"].as<JsonArrayConst>();
    if (list.isNull() || list.size() == 0 || list.size() > SESSION_MAX_ITEMS) {
        respondError(response, "bad_params");
        return;
    }
    const char *stock = data["stock_entry"] | "";

    SessionItem items[SESSION_MAX_ITEMS];
    memset(items, 0, sizeof(items));
    uint8_t n = 0;
    for (JsonVariantConst v : list) {
        JsonObjectConst e = v.as<JsonObjectConst>();
        const char *code = e["item_code"] | "";
        const char *target = e["target"] | "";
        uint8_t da, ta;
        if (code[0] == '\0') {
            respondError(response, "bad_params");
            return;
        }
        if (!iic_hexToUdid(target, items[n].udid) || !iic_findTiny(items[n].udid, da, ta)) {
            respondError(response, "container_not_found");
            return;
        }
        snprintf(items[n].itemCode, ITEM_CODE_LEN, "%s", code);
        items[n].quantity = e["quantity"] | 1;
        n++;
    }

    iic_setAllRed();
    bool ok = (wanted == SESSION_PICK) ? session_beginPick(items, n, stock)
                                       : session_beginPlace(items, n, stock);
    if (ok)
        respondOk(response, "started");
    else
        respondError(response, "busy");
}

static void processPick(const JsonVariantConst &data, JsonDocument &response) {
    startListSession(data, response, SESSION_PICK);
}

static void processPlace(const JsonVariantConst &data, JsonDocument &response) {
    startListSession(data, response, SESSION_PLACE);
}

// ---------------------------------------------------------------------------
// Shared attributes: owner and container to item links

static void loadOwnerFromNvs() {
    prefs.begin(NVS_NAMESPACE, true);
    String email = prefs.getString(NVS_EMAIL_KEY, "");
    prefs.end();
    email.trim();
    if (email.length() > 0) {
        snprintf(ownerEmail, sizeof(ownerEmail), "%s", email.c_str());
        claimed = true;
    }
}

static void setOwner(const char *email) {
    if (!email || email[0] == '\0')
        return;
    claimState = CLAIM_IDLE;
    claimSecretKey[0] = '\0';
    if (claimed && strcmp(ownerEmail, email) == 0)
        return;
    snprintf(ownerEmail, sizeof(ownerEmail), "%s", email);
    claimed = true;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.putString(NVS_EMAIL_KEY, ownerEmail);
    prefs.end();
    modulesDirty = true;
}

static void clearOwner() {
    if (!claimed)
        return;
    ownerEmail[0] = '\0';
    claimed = false;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.remove(NVS_EMAIL_KEY);
    prefs.end();
}

static void loadModules(JsonArrayConst arr) {
    linkCount = 0;
    for (JsonVariantConst v : arr) {
        if (linkCount >= MAX_LINKS)
            break;
        JsonObjectConst o = v.as<JsonObjectConst>();
        const char *udid = o["udid"] | "";
        const char *item = o["item_code"] | "";
        if (udid[0] == '\0')
            continue;
        snprintf(links[linkCount].udid, sizeof(links[linkCount].udid), "%s", udid);
        snprintf(links[linkCount].item, sizeof(links[linkCount].item), "%s", item);
        linkCount++;
    }
}

static void processSharedAttributes(const JsonObjectConst &data) {
    if (data.containsKey("association"))
        loadModules(data["association"].as<JsonArrayConst>());

    if (data.containsKey("email"))
        setOwner(data["email"] | "");

    if (data["deleted"].is<JsonArrayConst>()) {
        for (JsonVariantConst key : data["deleted"].as<JsonArrayConst>()) {
            const char *deletedKey = key.as<const char *>();
            if (deletedKey == nullptr)
                continue;
            if (strcmp(deletedKey, "email") == 0) {
                clearOwner();
                claimState = CLAIM_IDLE;
                claimSecretKey[0] = '\0';
            }
            if (strcmp(deletedKey, "association") == 0)
                linkCount = 0;
        }
    }
}

static void processSharedRequest(const JsonObjectConst &data) {
    processSharedAttributes(data);

    if (!data.containsKey("email")) {
        clearOwner();
        claimState = CLAIM_IDLE;
        claimSecretKey[0] = '\0';
    }
    if (!data.containsKey("association"))
        linkCount = 0;   // optional, same reasoning for the links
}

static void requestTimedOut() {
    Serial.println("Shared attribute request timed out");
    attrRequested = false;
    nextAttrRequestMs = millis() + ATTR_RETRY_INTERVAL_MS;
}

// ---------------------------------------------------------------------------
// Telemetry

static bool publishModules() {
    static char buf[MAX_CONTAINERS_TELEMETRY * UDID_HEX_SIZE];
    size_t pos = 0;
    buf[0] = '\0';

    uint8_t drawerCount = iic_getDrawerCount();
    for (uint8_t d = 0; d < drawerCount; d++) {
        uint8_t tinyCount = iic_getTinyCount(d);
        for (uint8_t t = 0; t < tinyCount; t++) {
            const uint8_t *udid = iic_getTinyUDID(d, t);
            if (udid == nullptr)
                continue;
            char hex[UDID_HEX_SIZE];
            iic_udidToHex(udid, hex);

            if (pos > 0) {
                if (pos + 1 >= sizeof(buf))
                    return false;
                buf[pos++] = ',';
                buf[pos] = '\0';
            }
            int written = snprintf(buf + pos, sizeof(buf) - pos, "%s", hex);
            if (written < 0 || pos + (size_t)written >= sizeof(buf))
                return false;
            pos += (size_t)written;
        }
    }

    return tb.sendTelemetryData("containers", buf);
}

// ---------------------------------------------------------------------------
// Provisioning

static String loadTokenFromNvs() {
    prefs.begin(NVS_NAMESPACE, true);
    String token = prefs.getString(NVS_TOKEN_KEY, "");
    prefs.end();
    token.trim();
    return token;
}

static bool saveTokenToNvs(const String &token) {
    prefs.begin(NVS_NAMESPACE, false);
    size_t written = prefs.putString(NVS_TOKEN_KEY, token);
    prefs.end();
    return written > 0;
}

static void processProvisionResponse(const JsonDocument &data) {
    const char *status = data["status"] | "";
    if (strcmp(status, "SUCCESS") != 0) {
        Serial.printf("Provisioning rejected: %s\n", (const char *)(data["errorMsg"] | status));
        provisionDone = true;
        return;
    }

    const char *type = data["credentialsType"] | "";
    const char *value = data["credentialsValue"] | "";
    if (strcmp(type, "ACCESS_TOKEN") == 0 && strlen(value) > 0) {
        if (saveTokenToNvs(String(value))) {
            accessToken = value;
            provisionSuccess = true;
            Serial.println("Provisioned, access token saved to NVS.");
        }
    }
    provisionDone = true;
}

static void runProvisioning() {
    if (!provisionRequestSent) {
        if ((int32_t)(millis() - nextAttemptMs) < 0)
            return;
        nextAttemptMs = millis() + RECONNECT_INTERVAL_MS;

        if (!tb.connect(TB_SERVER, "provision", TB_PORT)) {
            Serial.println("Provision connect failed");
            return;
        }

        provisionDone = false;
        provisionSuccess = false;

        static const Provision_Callback provisionCallback(
            Access_Token(), &processProvisionResponse, THINGSBOARD_PROVISION_DEVICE_KEY,
            THINGSBOARD_PROVISION_DEVICE_SECRET, deviceName);

        if (!prov.Provision_Request(provisionCallback)) {
            Serial.println("Provision request failed");
            tb.disconnect();
            return;
        }
        provisionRequestSent = true;
        provisionStartMs = millis();
        return;
    }

    tb.loop();

    if (provisionDone || millis() - provisionStartMs > PROVISION_TIMEOUT_MS) {
        tb.disconnect();
        provisionRequestSent = false;
        if (provisionSuccess)
            nextAttemptMs = millis(); // connect with the new token right away
        else
            Serial.println("Provisioning failed, will retry");
    }
}

// ---------------------------------------------------------------------------
// Claiming

static void generateClaimSecret(char *outBuf, size_t bufLen) {
    uint32_t code = esp_random() % 1000000UL;
    snprintf(outBuf, bufLen, "%06lu", (unsigned long)code);
}

static bool publishClaimRequest() {
    if (!tb.connected())
        return false;

    generateClaimSecret(claimSecretKey, sizeof(claimSecretKey));

    StaticJsonDocument<96> doc;
    doc["secretKey"] = claimSecretKey;
    doc["durationMs"] = CLAIM_DURATION_MS;

    char payload[96];
    size_t len = serializeJson(doc, payload, sizeof(payload));
    if (len == 0)
        return false;

    return mqttClient.publish(TB_CLAIM_TOPIC, (const uint8_t *)payload, len);
}

static void tickClaim() {
    uint32_t now = millis();
    if (claimState == CLAIM_ACTIVE && (int32_t)(now - claimDeadlineMs) >= 0) {
        claimState = CLAIM_EXPIRED;
        claimSecretKey[0] = '\0';
        claimRetryUntilMs = now + CLAIM_RETRY_MS;
    } else if (claimState == CLAIM_EXPIRED && (int32_t)(now - claimRetryUntilMs) >= 0) {
        claimState = CLAIM_IDLE;
    }
}

// ---------------------------------------------------------------------------
// Public API

void tb_init() {
    uint32_t suffix = (uint32_t)(ESP.getEfuseMac() >> 24) & 0xFFFFFF;
    snprintf(deviceName, sizeof(deviceName), "USC-RACK-%06lX", (unsigned long)suffix);
    accessToken = loadTokenFromNvs();
    loadOwnerFromNvs();
    if (accessToken.isEmpty())
        Serial.println("No token in NVS; will provision once Wi-Fi is connected.");
    else
        Serial.println("Loaded existing ThingsBoard access token from NVS.");
}

void tb_notifyModulesChanged() { modulesDirty = true; }

bool tb_isConnected() { return tb.connected(); }
bool tb_isProvisioned() { return !accessToken.isEmpty(); }
const char *tb_getDeviceName() { return deviceName; }

bool tb_isClaimed() { return claimed; }
const char *tb_getOwnerEmail() { return ownerEmail; }
ClaimState tb_getClaimState() { return claimState; }
const char *tb_getClaimSecret() { return claimSecretKey; }

uint32_t tb_getClaimRetrySeconds() {
    int32_t left = (int32_t)(claimRetryUntilMs - millis());
    return (left > 0) ? (uint32_t)((left + 999) / 1000) : 0;
}

bool tb_startClaim() {
    if (claimed || claimState == CLAIM_ACTIVE || !tb.connected())
        return false;
    if (!publishClaimRequest())
        return false;
    claimState = CLAIM_ACTIVE;
    claimDeadlineMs = millis() + CLAIM_DURATION_MS;
    Serial.println("Claim request published");
    return true;
}

const char *tb_getItemForUdid(const uint8_t *udid) {
    if (!udid)
        return nullptr;
    char hex[UDID_HEX_SIZE];
    iic_udidToHex(udid, hex);
    for (uint8_t i = 0; i < linkCount; i++) {
        if (strcasecmp(links[i].udid, hex) == 0)
            return links[i].item[0] ? links[i].item : nullptr;
    }
    return nullptr;
}

// Device initiated RPC:
// {"method": "picked", "params": {"stock_entry": "...", "list": [{"item_code", "target"}]}}
bool tb_sendResult(const char *method, const char *const *itemCodes,
                   const char *const *targets, uint8_t count, const char *stockEntry) {
    if (!tb.connected())
        return false;

    DynamicJsonDocument doc(MAX_TX_SIZE);
    doc["method"] = method;
    JsonObject params = doc.createNestedObject("params");
    if (stockEntry && stockEntry[0] != '\0')
        params["stock_entry"] = stockEntry;
    JsonArray list = params.createNestedArray("list"); // stays [] when count == 0
    for (uint8_t i = 0; i < count; i++) {
        JsonObject e = list.createNestedObject();
        e["item_code"] = itemCodes[i];
        e["target"] = targets[i];
    }
    if (doc.overflowed())
        return false;

    static char payload[MAX_TX_SIZE];
    size_t len = serializeJson(doc, payload, sizeof(payload));
    if (len == 0 || len >= sizeof(payload))
        return false;

    char topic[40];
    snprintf(topic, sizeof(topic), "v1/devices/me/rpc/request/%lu", (unsigned long)rpcRequestId++);
    return mqttClient.publish(topic, (const uint8_t *)payload, len);
}

void tb_update() {
    tickClaim();

    if (!wifi_isConnected()) {
        attrRequested = false;
        provisionRequestSent = false;
        return;
    }

    if (accessToken.isEmpty()) {
        runProvisioning();
        return;
    }

    if (!tb.connected()) {
        attrRequested = false; // the request is repeated on every new connection
        if ((int32_t)(millis() - nextAttemptMs) < 0)
            return;
        nextAttemptMs = millis() + RECONNECT_INTERVAL_MS;

        if (!tb.connect(TB_SERVER, accessToken.c_str(), TB_PORT)) {
            Serial.println("ThingsBoard connect failed");
            return;
        }
        modulesDirty = true;
        nextAttrRequestMs = millis();
    }

    if (!rpcSubscribed) {
        static const std::array<RPC_Callback, 5U> callbacks = {
            RPC_Callback{"testleds", processTestLeds},
            RPC_Callback{"alltinypsa", processAllTinyPsa},
            RPC_Callback{"associate", processAssociate},
            RPC_Callback{"pick", processPick},
            RPC_Callback{"place", processPlace}};
        if (!rpc.RPC_Subscribe(callbacks.cbegin(), callbacks.cend())) {
            Serial.println("RPC subscribe failed");
            tb.disconnect();
            return;
        }
        rpcSubscribed = true;
    }

    if (!attrSubscribed) {
        static const Shared_Attribute_Callback<MAX_ATTRIBUTE_FIELDS> attributesCallback(
            &processSharedAttributes, SHARED_ATTRIBUTES_LIST.cbegin(),
            SHARED_ATTRIBUTES_LIST.cend());
        if (!sharedUpdate.Shared_Attributes_Subscribe(attributesCallback)) {
            Serial.println("Attribute subscribe failed");
            tb.disconnect();
            return;
        }
        attrSubscribed = true;
    }

    if (!attrRequested && (int32_t)(millis() - nextAttrRequestMs) >= 0) {
        static const Attribute_Request_Callback<MAX_ATTRIBUTE_FIELDS> requestCallback(
            &processSharedRequest, REQUEST_TIMEOUT_MICROSECONDS, &requestTimedOut,
            SHARED_ATTRIBUTES_LIST);
        if (attrRequest.Shared_Attributes_Request(requestCallback)) {
            attrRequested = true;
        } else {
            Serial.println("Attribute request failed");
            nextAttrRequestMs = millis() + ATTR_RETRY_INTERVAL_MS;
        }
    }

    uint32_t now = millis();
    bool telemetryDue = modulesDirty || !hasPublishedTelemetry ||
                        (now - lastTelemetryMs >= TELEMETRY_INTERVAL_MS);

    if (telemetryDue && publishModules()) {
        modulesDirty = false;
        hasPublishedTelemetry = true;
        lastTelemetryMs = now;
    }

    tb.loop();
}